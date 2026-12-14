/* The DS's real-time clock reads the host's time (core/io/rtc.cpp updateDateTime: time(), localtime()). The
 * link wraps both (--wrap=time,--wrap=localtime) so every build and every run sees the same date: games seed
 * their random numbers from it, and frame hashes must not depend on the day. The frontend gets a real clock
 * later (M5, DESIGN.md 3). Same fixed time as the baseline harness (speed/headless.cpp:78). */
#include <time.h>

extern "C" time_t __wrap_time(time_t *t)
{
    time_t fixed = 1767268800; /* 2026-01-01 12:00:00 UTC */
    if (t) *t = fixed;
    return fixed;
}

extern "C" struct tm *__wrap_localtime(const time_t *t) { return gmtime(t); }
