#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "config.h"
#include "keymap.h"
#include "layout.h"
#include "pacer.h"
#include "platform.h"
#include "selfstore.h"

app_config cfg;

void config_defaults(void)
{
    memset(&cfg, 0, sizeof cfg);
    cfg.layout = LAYOUT_SINGLE;
    cfg.swap = 0;          /* the top screen first (tab swaps) */
    cfg.frameskip = 0;
    cfg.skip_max = PACER_FLOOR_DEFAULT;   /* dec12-pace: one picture in 2 at the least (pacer.h) */
    cfg.hud = 1;
    cfg.sound = 2;         /* Auto: plays at 90% speed or more */
    cfg.volume = 14;
    cfg.touch_mode = 0;
    cfg.touch_peek = 0;
    cfg.slot = 1;
    /* fe/trim (2026-12-13: the on-chip memory and JIT settings were never turned off, so their switches are gone): no
     * tiles; the fast CPU on and ON-CHIP MEMORY On 2 at every start (jit_boot, sram_mode_boot: a block's 0 is turned on
     * there, unless that start switches it off for itself after a crash or ESC) */
    cfg.cpu_jit = 1;
    cfg.jit_mask = -1;
    cfg.sram = 3;          /* On 2 (srammode.c: the settings' 3, the core's level 2) */
    cfg.harvest = 1;       /* review F3: the harvest set on; a block without the line keeps it on */
    cfg.sndhle = CONFIG_SNDHLE_DEFAULT;   /* perf/snd-hle: a block without the line keeps the default */
    snprintf(cfg.jit_state, sizeof cfg.jit_state, "OK");
    keymap_defaults();
}

static const struct { const char *name; int *v; int lo, hi; } ints[] = {
    { "layout", &cfg.layout, 0, LAYOUT_COUNT - 1 }, { "swap", &cfg.swap, 0, 1 },
    { "frameskip", &cfg.frameskip, 0, 10 }, { "hud", &cfg.hud, 0, 1 }, { "sound", &cfg.sound, 0, 2 },
    { "volume", &cfg.volume, 0, 20 }, { "touch_mode", &cfg.touch_mode, 0, 1 },
    { "touch_peek", &cfg.touch_peek, 0, 1 }, { "slot", &cfg.slot, 1, 5 }, { "help_seen", &cfg.help_seen, 0, 1 },
    /* fe/trim: cpu_jit and sram are still read and written (no tile sets them): a block of this build read by an older
     * one keeps the fast CPU and On 2 on (or off after a start that switched them off); read here, a 0 (an older
     * build's Off, or the run after a crash) is put back on at the next start by jit_boot / sram_mode_boot. sram 2 and
     * 4 (Test, Test 2) are kept as hidden values for a speed-test measurement (srammode.c) */
    { "cpu_jit", &cfg.cpu_jit, 0, 1 }, { "jit_mask", &cfg.jit_mask, -1, 0xFFFF }, { "sram", &cfg.sram, 0, 4 },
    { "cpu_speed", &cfg.cpu_speed, 0, 3 },   /* clock1: gpSP's name and index (clockmode.h) */
    /* dec12-pace: gpSP's Frameskip value, automatic's floor (a block without the line: the default) */
    { "frameskip_max", &cfg.skip_max, 1, PACER_FLOOR_MAX },
    { "harvest", &cfg.harvest, 0, 1 },   /* review F3 (harvest.h): hidden, read at a game's start */
    { "proflog", &cfg.proflog, 0, 1 },   /* logger-off (proflog.h proflog_buckets): hidden, read at a game's open */
    { "sndhle", &cfg.sndhle, 0, 3 },     /* perf/snd-hle (harvest.h sndhle_apply): hidden, read at a game's start; 0 off,
                                          * 1 strict, 2 known builds, 3 any recognised driver (integ/r3: the default) */
};
#define NINTS (sizeof ints / sizeof *ints)
/* text lines (the fast CPU's marker and what is kept about it); a line missing (an older block) keeps the default */
static const struct { const char *name; char *v; size_t size; } texts[] = {
    { "jit_state", cfg.jit_state, sizeof cfg.jit_state }, { "jit_seen", cfg.jit_seen, sizeof cfg.jit_seen },
    { "jit_fatal", cfg.jit_fatal, sizeof cfg.jit_fatal }, { "jit_info", cfg.jit_info, sizeof cfg.jit_info },
    { "sram_seen", cfg.sram_seen, sizeof cfg.sram_seen }, { "cpu_seen", cfg.cpu_seen, sizeof cfg.cpu_seen },
};
#define NTEXTS (sizeof texts / sizeof *texts)

/* "key.Swap screens" would hold spaces: actions are written by index ("key.13=tab"). */
size_t config_format(char *buf, size_t size)
{
    size_t n = 0;
#define PUT(...) do { int k = snprintf(buf + (n < size ? n : size), n < size ? size - n : 0, __VA_ARGS__); n += k > 0 ? (size_t) k : 0; } while (0)
    PUT("nds4nspire settings 1\n");
    for (size_t i = 0; i < NINTS; i++) PUT("%s=%d\n", ints[i].name, *ints[i].v);
    PUT("last_game=%s\n", cfg.last_game);
    for (size_t i = 0; i < NTEXTS; i++)
        if (texts[i].v[0]) PUT("%s=%s\n", texts[i].name, texts[i].v);
    for (int a = 0; a < ACT_COUNT; a++) {
        PUT("key.%d=", a);
        for (int s = 0; s < KEY_SLOTS; s++) {
            const char *nm = keymap_key_name(keymap[a][s]);
            if (keymap[a][s] && nm) PUT("%s%s", s ? "," : "", nm);
        }
        PUT("\n");
    }
#undef PUT
    return n;
}

void config_parse(const char *text)
{
    const char *p = text;
    uint8_t seen[ACT_COUNT] = { 0 };
    int any_key = 0;
    while (p && *p) {
        const char *end = strchr(p, '\n');
        size_t len = end ? (size_t) (end - p) : strlen(p);
        char line[256];
        if (len >= sizeof line) len = sizeof line - 1;
        memcpy(line, p, len);
        line[len] = 0;
        p = end ? end + 1 : NULL;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        const char *val = eq + 1;
        for (size_t i = 0; i < NINTS; i++)
            if (!strcmp(line, ints[i].name)) {
                int v = atoi(val);
                if (v >= ints[i].lo && v <= ints[i].hi) *ints[i].v = v;
            }
        if (!strcmp(line, "last_game")) snprintf(cfg.last_game, sizeof cfg.last_game, "%s", val);
        for (size_t i = 0; i < NTEXTS; i++)
            if (!strcmp(line, texts[i].name)) snprintf(texts[i].v, texts[i].size, "%s", val);
        if (!strncmp(line, "key.", 4)) {
            int a = atoi(line + 4);
            if (a < 0 || a >= ACT_COUNT) continue;
            char tmp[64];
            snprintf(tmp, sizeof tmp, "%s", val);
            uint8_t k[KEY_SLOTS] = { 0 };
            int s = 0;
            for (char *t = strtok(tmp, ","); t && s < KEY_SLOTS; t = strtok(NULL, ",")) {
                int key = keymap_key_by_name(t);
                if (key) k[s++] = (uint8_t) key;
            }
            memcpy(keymap[a], k, sizeof k);
            seen[a] = 1;
            any_key = 1;
        }
    }
    if (any_key) keymap_drop_clashing_defaults(seen);
}

int config_load(void)
{
    const char *prog = platform_program_path();
    if (!prog) return 0;
    char *text = selfstore_read(prog);
    if (!text) return 0;
    config_parse(text);
    free(text);
    return 1;
}

int config_save(void)
{
    const char *prog = platform_program_path();
    static char buf[SELFSTORE_SIZE];   /* static: also called on the abort path (jitmode.c jit_on_abort), deep in the stack */
    if (!prog) return 0;
    if (config_format(buf, sizeof buf) >= sizeof buf) return 0;
    return selfstore_write(prog, buf);
}
