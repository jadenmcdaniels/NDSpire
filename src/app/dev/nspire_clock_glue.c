/* nds4nspire: the one file that builds gpSP r19's nspire_clock.c (src/app/dev, copied; PROVENANCE.md).
 *   - The calculator (_TINSPIRE): nspire_clock.c as gpSP builds it, its switch nspire/clock_switch_nspire.S copied
 *     beside it (clock_switch_nspire.S).
 *   - The PC program and fe_units: nspire_clock.c with gpSP's NSPIRE_CLOCK_FAKE_HW (its hardware part left out, the
 *     clock registers variables) and gpSP's own fakes of its two switches, from gpSP's tests/host/frontend_tests.c
 *     (70e9ce2, lines 4204-4262: switch_clock, cx_switch_clock, the registers at 33 << 24 | 0x03 and the CX's 132 MHz),
 *     extended with the knobs of nspire_clock_fake_t (nspire_clock_compat.h).
 * And the state nspire_clock.c keeps, read for the frontend (nspire_clock_get) - our code, not gpSP's. */
#define NSPIRE_CLOCK_GLUE
#include "nspire_clock_compat.h"

#ifdef NSPIRE_CLOCK_FAKE_HW
int nspire_clock_fake_cx2 = 1;
u32 nspire_clock_fake_control = 33u << 24 | 0x020303;   /* CX II: x33, 396 MHz (gpSP's test: 0x03 below; a CX II's 020303) */
static u32 fake_cx_clock_now = 22u << 15 | 1u << 21 | 1u << 12 | 1u << 1;   /* CX: 132 MHz, bus 66 (gpSP's test) */
#define CLOCK_CONTROL nspire_clock_fake_control
#define CX_CLOCK_NOW fake_cx_clock_now
#endif

#include "nspire_clock.c"

#ifdef NSPIRE_CLOCK_FAKE_HW
nspire_clock_fake_t nspire_clock_fake = { 0, 0, 0, 33, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, NULL };
int nspire_clock_fake_pll = 33;
uint32_t platform_time(void);

/* what gpSP's measure_mhz reads: the CPU's cycles against the 12 MHz count; a count that follows the PLL (pll_follows)
 * scales with it, so the measure reads the multiplier its rate was timed at (the program's start, the OS's) */
static u32 fake_measure(void)
{
  return (u32)(nspire_clock_fake.pll_follows ? nspire_clock_fake.os_multiplier : nspire_clock_fake_pll) * 12;
}

/* gpSP's fake (frontend_tests.c:4231-4247), with the stuck step and the freeze added. As the real switch: the timer
 * re-timed after a switch that was tried (nspire_clock.c:253-254). */
static u32 switch_clock(u32 value)
{
  int now, want;

  if (nspire_clock_fake_control == value)
    return fake_measure();
  last_switch.before = nspire_clock_fake_control;
  last_switch.target = value;
  last_switch.result = last_switch.ticks = 0;
  last_switch.refused = NULL;
  nspire_clock_fake.switches++;
  now = CLOCK_MULTIPLIER(nspire_clock_fake_control);
  want = CLOCK_MULTIPLIER(value);
  if (nspire_clock_fake.refuse > 0)
  {
    nspire_clock_fake.refuse--;
    last_switch.refused = "power controller in an unknown state";
  }
  else if (nspire_clock_fake.no_lower && want < now)
    last_switch.refused = "power controller in an unknown state";
  else if (nspire_clock_fake.lcd_refused)
    last_switch.refused = "LCD reads normal memory";
  else
  {
    if (nspire_clock_fake.freeze_at && want >= nspire_clock_fake.freeze_at && want > now && nspire_clock_fake.on_freeze)
      nspire_clock_fake.on_freeze(want);
    if (nspire_clock_fake.stuck_at && want > nspire_clock_fake.stuck_at && now < nspire_clock_fake.stuck_at)
    {
      /* a step timed out on the way up: the clock (and, after switch_clock's correction, the register) there */
      value = (value & ~(0x3Fu << 24)) | (u32)nspire_clock_fake.stuck_at << 24;
      last_switch.result = 0x200 | (u32)(nspire_clock_fake.stuck_at - now);
    }
    else
      last_switch.result = (u32)(want > now ? want - now : now - want);
    nspire_clock_fake_control = value;
    nspire_clock_fake_pll = CLOCK_MULTIPLIER(value);
  }
  last_switch.mhz = fake_measure();
  /* gpSP's correction (nspire_clock.c:246-248): the register set to the clock measured when they disagree */
  {
    int running = (int)((last_switch.mhz + 6) / 12);
    if (!clock_matches(last_switch.mhz, CLOCK_MULTIPLIER(nspire_clock_fake_control)) && clock_matches(last_switch.mhz, running))
      nspire_clock_fake_control = (nspire_clock_fake_control & ~(0x3Fu << 24)) | (u32)running << 24;
  }
  last_switch.after = nspire_clock_fake_control;
  if (!last_switch.refused)
    nspire_timer_recheck();
  return last_switch.mhz;
}

/* gpSP's fake (frontend_tests.c:4249-4265): only an older CX's path reaches it */
static u32 cx_switch_clock(u32 value)
{
  if (fake_cx_clock_now == value)
    return cx_cpu_mhz(value);
  last_switch.before = fake_cx_clock_now;
  last_switch.target = value;
  last_switch.refused = NULL;
  if (nspire_clock_fake.refuse > 0)
  {
    nspire_clock_fake.refuse--;
    last_switch.refused = "power controller busy";
  }
  else
    fake_cx_clock_now = value;
  last_switch.after = fake_cx_clock_now;
  return last_switch.mhz = cx_cpu_mhz(fake_cx_clock_now);
}

void nspire_clock_fake_power_on(void)
{
  crashed = clock_raised = marker_written = marker_multiplier = failed_multiplier = lower_failed = 0;
  marker_game = 0;
  clock_mhz = 0;
  shown_multiplier = -1;
  os_clock_control = 0;
  memset(&last_switch, 0, sizeof(last_switch));
  nspire_clock_crashed_rom[0] = 0;
  nspire_clock_fake_control = (u32)nspire_clock_fake.os_multiplier << 24 | 0x020303;
  nspire_clock_fake_pll = nspire_clock_fake.os_multiplier;
}

void nspire_clock_fake_os_switch(int multiplier)
{
  nspire_clock_fake_control = (nspire_clock_fake_control & ~(0x3Fu << 24)) | (u32)multiplier << 24;
  nspire_clock_fake_pll = multiplier;
}

/* the platform's half on the PC: the virtual timer always runs and never changes its rate */
void nspire_timer_recheck(void) { nspire_clock_fake.rechecks++; }
int nspire_clock_timer_runs(void) { return !nspire_clock_fake.no_timer; }
void nspire_clock_timer_info(u32 *rate, u32 *switches)
{
  *rate = NSPIRE_TICK_HZ;
  *switches = nspire_clock_fake.rechecks;
}
u32 nspire_clock_rtc_seconds(void) { return platform_time(); }
#endif

/* (read in every HUD draw: Ndless's is_cx2 is a syscall, asked once) */
void nspire_clock_get(nspire_clock_state *s)
{
  static int cx2 = -1;
  if (cx2 < 0)
    cx2 = is_cx2;
  memset(s, 0, sizeof(*s));
  s->raised = clock_raised;
  s->mhz = clock_mhz;
#ifdef NSPIRE_CLOCK_FAKE_HW
  cx2 = is_cx2;   /* (a test changes it) */
#endif
  s->control = cx2 ? CLOCK_CONTROL : 0;
  s->os_control = os_clock_control;
  s->failed = failed_multiplier;
  s->marker = marker_written;
  s->marker_multiplier = marker_multiplier;
  s->lower_failed = lower_failed;
  s->before = last_switch.before;
  s->target = last_switch.target;
  s->after = last_switch.after;
  s->result = last_switch.result;
  s->ticks = last_switch.ticks;
  s->refused = last_switch.refused;
}


/* review 2 of clock1, 3 and 4 (ours): gpSP's lowering, from a register set to the multiplier the CPU really runs at
 * (a register write alone changes nothing: PocketSNES FINDINGS "Switching the clock") to the OS's x33 */
int nspire_clock_force_lower(int running)
{
  u32 os = os_clock_control ? os_clock_control : CLOCK_CONTROL;

  os = (os & ~(0x3Fu << 24)) | 33u << 24;
  if (running > 0 && running < 64)
    CLOCK_CONTROL = (CLOCK_CONTROL & ~(0x3Fu << 24)) | (u32)running << 24;
  os_clock_control = os;
  clock_raised = 1;
  nspire_clock_normal();
  return !clock_raised;
}

/* review 2 of clock1, 5 (ours): raised, and the register is no longer what the last switch left: the OS switched */
int nspire_clock_os_took_over(void)
{
  if (!clock_raised || CLOCK_MULTIPLIER(CLOCK_CONTROL) == CLOCK_MULTIPLIER(last_switch.after))
    return 0;
  clock_raised = 0;
  clock_mhz = 0;
  os_clock_control = CLOCK_CONTROL;
  return 1;
}
