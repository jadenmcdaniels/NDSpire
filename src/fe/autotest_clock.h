/* 396 MHz with the cable in, for the autotest's server (autotest_clock.c). os_lcd: the OS's LCD buffer (on-chip);
 * measured: the CPU's clock in MHz, timed. said: one line about it. NULL, or why not (then at the OS's speed again). */
#ifndef AUTOTEST_CLOCK_H
#define AUTOTEST_CLOCK_H
#include <stdint.h>
const char *autotest_clock_396(uint32_t os_lcd, uint32_t (*measured)(void), char *said, unsigned n);
int autotest_clock_back(uint32_t os_lcd, uint32_t (*measured)(void));
#endif
