#ifndef APP_HARVEST_H
#define APP_HARVEST_H
/* The dec12-harvest set on (1) or off (0) for the game about to open (harvest.c; config key "harvest"). */
void harvest_apply(int on);
/* perf/snd-hle: the audible ARM7 sound-driver HLE for the game about to open (config key "sndhle", default
 * CONFIG_SNDHLE_DEFAULT = 3 in config.h since integ/r3): 0 off; 1 the driver builds it knows (snd_hle.cpp k_snd_known)
 * in strict mode (only what the shadow gate compared, SndDrv::k_seen); 2 the known builds on every implemented path;
 * 3 any recognised NitroSDK driver on every implemented path */
void sndhle_apply(int on);
#endif
