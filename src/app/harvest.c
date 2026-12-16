/* dec12-harvest review F3: the hidden setting "harvest" (config.h, default 1) turns the whole set taken from
 * perf/dec06-plat60 on or off at a game's start: the display-list cache and its culling, joining and write watch
 * (gpu_3d.cpp nds_dlcache, nds_dlcull, nds_dlcoal, nds_dlwatch), the JIT's one-call GXFIFO store (nds_gx32) and both
 * idle and running HBlank replay (irq_memo_glue.h nds_memo_x). A player whose game draws wrong with them sets harvest=0 in the
 * settings and needs no other build. (weak: a core without them, and the frontend's unit tests) */
#include "harvest.h"

extern int nds_dlcache __attribute__((weak));
extern int nds_dlcull __attribute__((weak));
extern int nds_gx32 __attribute__((weak));
extern int nds_dlcoal __attribute__((weak));
extern int nds_dlwatch __attribute__((weak));
extern int nds_memo_x __attribute__((weak));

extern int nds_snd_hle __attribute__((weak));

void sndhle_apply(int on)
{
    /* 0..3 (config.c holds the key to 0..3; integ/r3: 3, any recognised driver, is the default) */
    if (&nds_snd_hle) nds_snd_hle = on;
}

void harvest_apply(int on)
{
    int v = on ? 1 : 0;
    if (&nds_dlcache) nds_dlcache = v;
    if (&nds_dlcull) nds_dlcull = v;
    if (&nds_gx32) nds_gx32 = v;
    if (&nds_dlcoal) nds_dlcoal = v;
    if (&nds_dlwatch) nds_dlwatch = v;
    if (&nds_memo_x) nds_memo_x = on ? 7 : 0;
}
