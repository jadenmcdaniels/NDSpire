/* dec12-harvest review F3: the hidden setting "harvest" (config.h, default 1) turns the core's speed-ups on or off at a
 * game's start (fe_api.h nds_core_set_speedups: the display-list cache and what goes with it, the one-call GXFIFO store, the
 * H-blank replays). A player whose game draws wrong with them sets harvest=0 in the settings and needs no other build. */
#include "harvest.h"
#include "fe_api.h"

/* 0..3 (config.c holds the key to 0..3; integ/r3: 3, any recognised driver, is the default) */
void sndhle_apply(int on) { nds_core_set_sound_driver(on); }

void harvest_apply(int on) { nds_core_set_speedups(on != 0); }
