/* nds4nspire: what gpSP r19's nspire_clock.c (copied into src/app/dev, PROVENANCE.md) expects from the rest of gpSP,
 * given by nds4nspire. Included first by nspire_clock_glue.c (the one file that builds nspire_clock.c: for the
 * calculator, or with gpSP's NSPIRE_CLOCK_FAKE_HW for the PC program and fe_units) and by clockmode.c (the frontend's
 * side: the setting, the marker's write rules, the status lines).
 *
 * gpSP's names are mapped onto nds4nspire's here, so that nspire_clock.c stays gpSP's text: nds4nspire already has a
 * different nspire_cpu_mhz (tns_main.c's variable, the clock register at the start), and the other names would
 * otherwise come from dev_compat.c, which a SOUND=0 build and fe_units do not link. Who defines each:
 *   nspire_clock_ticks, _timer_recheck, _timer_runs, _timer_info, _os_screen, _lcd_portrait: platform_nspire.c
 *     (the calculator) or nspire_clock_glue.c's fake (the PC);
 *   nspire_clock_osd_message, _save_file, _folder_had, _fopen, _fclose, _remove, _game_path, _speed: clockmode.c. */
#ifndef NSPIRE_CLOCK_COMPAT_H
#define NSPIRE_CLOCK_COMPAT_H
#if !defined(_TINSPIRE) && !defined(NSPIRE_CLOCK_FAKE_HW)
#define NSPIRE_CLOCK_FAKE_HW   /* anything but the calculator: gpSP's fake (nspire_clock_glue.c) */
#endif
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;

#define nspire_cpu_mhz         nspire_clock_cpu_mhz     /* gpSP's measured-clock function */
#define nspire_ticks           nspire_clock_ticks       /* platform_ticks: 32768 Hz */
#define nspire_timer_recheck   nspire_clock_timer_recheck
#define nspire_osd_message     nspire_clock_osd_message /* app_osd: the HUD's place in a game, the band in a menu */
#define nspire_save_file       nspire_clock_save_file   /* a name in the files folder (platform_files_dir) */
#define nspire_save_folder_had nspire_clock_folder_had  /* is that file there (gpSP: the folder's names read at start) */
#define os_screen              nspire_clock_os_screen   /* the OS's LCD buffer (on-chip, 0xA8000000-0xA803FFFF) */
#define nspire_lcd_portrait    nspire_clock_lcd_portrait
#define gamepak_filename       nspire_clock_game_path   /* the game the marker names */
#define nspire_cpu_speed       nspire_clock_speed       /* the setting: an index of gpSP's multipliers[] */

#ifndef NSPIRE_TICK_HZ
#define NSPIRE_TICK_HZ 32768u
#endif
u32 nspire_ticks(void);
void nspire_timer_recheck(void);
void nspire_osd_message(const char *format, ...) __attribute__((format(printf, 1, 2)));
void nspire_save_file(char *out, size_t size, const char *name);
int nspire_save_folder_had(const char *name);
extern u16 *os_screen;
extern int nspire_lcd_portrait;
extern char gamepak_filename[512];
extern u32 nspire_cpu_speed;

#ifdef NSPIRE_CLOCK_FAKE_HW
/* the PC: a CX II unless a test says otherwise (gpSP's frontend_tests host_is_cx2) */
extern int nspire_clock_fake_cx2;
#define is_cx2 nspire_clock_fake_cx2
#define is_classic 0
#else
#include <os.h>
#include <libndls.h>   /* is_cx2, is_classic */
#endif

/* The marker's file calls (fopen "w"/"a", fclose, remove) go through the frontend's write rules (clockmode.c: direct
 * at the start, before USB; later the USB-quiet wait, a raise skipped when the USB tree stays busy). Only inside
 * nspire_clock_glue.c, after <stdio.h>. */
FILE *nspire_clock_fopen(const char *path, const char *mode);
int nspire_clock_fclose(FILE *f);
int nspire_clock_remove(const char *path);
#ifdef NSPIRE_CLOCK_GLUE
#define fopen  nspire_clock_fopen
#define fclose nspire_clock_fclose
#define remove nspire_clock_remove
#endif

/* ---- nds4nspire's additions (nspire_clock_glue.c), not in gpSP ---- */
/* What nspire_clock.c keeps (its statics), for the status lines, the log and the tests. */
typedef struct {
    int raised;              /* clock_raised: counted as raised until measured back at the OS's speed */
    u32 mhz;                 /* clock_mhz: measured after the last switch, 0 if none */
    u32 control;             /* the clock register now (0x90140030; the fake's on the PC) */
    u32 os_control;          /* os_clock_control: the OS's setting, put back after a raised one */
    int failed;              /* failed_multiplier: a raise that did not get there (not tried again) */
    int marker;              /* marker_written */
    int marker_multiplier;
    int lower_failed;        /* the OS's speed was not put back */
    u32 before, target, after, result, ticks;   /* last_switch */
    const char *refused;     /* why the last switch was not tried, or NULL */
} nspire_clock_state;
void nspire_clock_get(nspire_clock_state *s);
/* the platform's timer (platform_nspire.c): 1 if it runs (the switch's check times against it); its rate in use and
 * the switches gpSP's code made (each calls nspire_timer_recheck: counted there) */
int nspire_clock_timer_runs(void);
void nspire_clock_timer_info(u32 *rate, u32 *switches);
/* the real-time clock's seconds (0x90090000: its own 32 kHz crystal, independent of the PLL): clockmode.c's watch */
u32 nspire_clock_rtc_seconds(void);
/* the clock put back from 'running' (the multiplier the CPU really runs at, 0: the register's) to the OS's x33 with
 * gpSP's switch (the register set to it first: a register write alone changes nothing); 1 when measured back */
int nspire_clock_force_lower(int running);
/* raised, but the register holds neither the speed raised to nor what gpSP has put: the OS switched itself: counted
 * as not raised, the OS's setting taken as its own; 1 when so */
int nspire_clock_os_took_over(void);
#ifdef NSPIRE_CLOCK_FAKE_HW
/* the fake's knobs (gpSP's test fakes, plus): refuse the next N switches (switch_clock's checks); a raise stops at
 * multiplier stuck_at (a step that did not finish, as seen once at 420 on the way up); a raise to freeze_at or
 * above "freezes the calculator" (on_freeze: the PC program exits there without any cleanup); the OS's setting
 * (x24: the USB cable); no_timer: the platform's timer does not run. switches counts the switches tried, rechecks
 * the timer's re-timings. The register's other bits are a CX II's (21020303 at x33, gpSP's logs). */
typedef struct {
    int refuse, stuck_at, freeze_at, os_multiplier, no_timer;
    int lcd_refused;
    int no_lower;      /* every lowering refused (the PC's "nolower": the quit that cannot put the OS's speed back) */
    int pll_follows;   /* the 12 MHz count follows the PLL: gpSP's measure reads the old speed (review 2, 3) */
    /* (lcd_refused: the switch refuses as the real one does with os_screen NULL, "LCD reads normal memory") */
    unsigned switches, rechecks;
    void (*on_freeze)(int multiplier);
} nspire_clock_fake_t;
extern nspire_clock_fake_t nspire_clock_fake;
extern u32 nspire_clock_fake_control;
extern int nspire_clock_fake_pll;   /* the multiplier the fake CPU really runs at */
void nspire_clock_fake_os_switch(int multiplier);   /* the OS's own switch (a cable plugged or pulled) */
/* a new start after a freeze or a reset: nspire_clock.c's memory as at power-on, the register at the OS's setting;
 * the files stay as they are */
void nspire_clock_fake_power_on(void);
#endif
#endif
