/* platform.h calls the menus need on the calculator, kept apart from platform_nspire.c (which three hardware reviews
 * covered and this file leaves alone). Nothing here touches the hardware itself. */
#include <time.h>
#include "platform.h"

/* gpSP r19 calls time(NULL) for its menus' "2 HOURS AGO" on the same calculators (gui.c:250, nspire_save_manager.c:313):
 * newlib's time() through Ndless's syscalls, the RTC's seconds. */
uint32_t platform_time(void) { return (uint32_t) time(NULL); }
