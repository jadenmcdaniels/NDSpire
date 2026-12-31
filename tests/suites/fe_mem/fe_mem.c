/* fe_mem (fe/polish1): the memory check's ROM cache for a set of free-heap cases, through the PC program's own open
 * (build/pc/nds4nspire --free-kb N: the heap after the program is N KB, shared by the ROM cache and the open, as on the
 * calculator) with the fast CPU on and the geometry skip asked for (spirits_ds.nds, read in place through a symlink
 * named as on the calculator). The figure N of "memory: the open needs N KB more" (the rest with the JIT and the skip)
 * comes from a run with room to spare; then: room for all (cache 4096 KB), room for the rest and 2,600 KB (the cache
 * cut to the 256 KB step that fits, the skip on), room for the rest and 1 MB (1024 KB, the skip on), less (the skip off,
 * the cache cut from 4 MB again to what fits), and no room for the JIT (the game without it). Before (master 863c637):
 * the cache went from 4096 to 1024 KB at once, and with room for the rest but not the skip it kept 4096 KB and dropped
 * the skip. The logger's header says the cache taken. Item 2: the read-ahead (romsrc.c fill_ahead) gives every frame
 * the same hash as without it (--no-ahead), with a 64 KB cache. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include "check.h"

#define D "build/tests/fe_mem"
#define ROM NDSPIRE_TESTROMS_DIR "spirits_ds.nds"
static int run(const char *cmd) { int r = system(cmd); return r == -1 ? -1 : WEXITSTATUS(r); }
static int has_in(const char *log, const char *text)
{
    char cmd[512];
    snprintf(cmd, sizeof cmd, "grep -qF -- '%s' %s", text, log);
    return run(cmd) == 0;
}
static void program_jit_on(void)
{
    FILE *f = fopen(D "/prog.tns", "wb");
    const char *text = "nds4nspire settings 1\ncpu_jit=1\njit_mask=0\njit_state=OK\nhelp_seen=1\n";
    for (int i = 0; i < 3000; i++) fputc((i * 37 + 11) & 0xFF, f);
    size_t n = strlen(text);
    fwrite(text, 1, n, f);
    for (size_t i = n; i < 4096; i++) fputc(0, f);
    unsigned char ft[16] = { 'N', 'D', 'S', '4', 'N', 'C', 'F', 'G', (unsigned char) n, (unsigned char) (n >> 8), 0, 0, 0, 16, 0, 0 };
    fwrite(ft, 1, 16, f);
    fclose(f);
}
/* one open with N KB of heap (0: malloc); returns the run's status */
static int fe(const char *name, unsigned free_kb)
{
    char cmd[1024];
    program_jit_on();
    snprintf(cmd, sizeof cmd, "mkdir -p " D "/%s && rm -f " D "/%s/* && : > " D "/%s.log && " NDSPIRE_BUILD_DIR "/pc/nds4nspire --games " D
             "/games --files " D "/%s --program " D "/prog.tns --log " D "/%s.log --seen-help --game " D
             "/games/spirits_ds.nds.tns --no-savedb --frameskip 1 %s%u --script tests/suites/fe_mem/open.script 2>/dev/null",
             name, name, name, name, name, free_kb ? "--free-kb " : "--cache ", free_kb ? free_kb : 4096);
    return run(cmd);
}
static unsigned dl_kb;   /* the display-list cache in the last need_of's line (KB) */
/* the last "memory: the open needs N KB more (... jit J ...; geometry skip G; display lists D; cache C KB taken" of a log */
static void need_of(const char *name, unsigned *need, unsigned *jit, unsigned *geom, unsigned *cache)
{
    char p[256], line[600];
    snprintf(p, sizeof p, D "/%s.log", name);
    FILE *f = fopen(p, "r");
    *need = *jit = *geom = *cache = dl_kb = 0;
    while (f && fgets(line, sizeof line, f)) {
        unsigned a, c, e, b, j, r, s, u, g, d, k;
        if (sscanf(line, "memory: the open needs %u KB more (core %u, extra %u, block caches %u, jit %u, 3d arena %u, save %u, "
                   "usb drive %u; geometry skip %u; display lists %u; cache %u KB taken", &a, &c, &e, &b, &j, &r, &s, &u, &g, &d, &k) == 11) {
            *need = a; *jit = j >> 10; *geom = g >> 10; dl_kb = d >> 10; *cache = k;
        }
    }
    if (f) fclose(f);
}
/* the logger's header: "ROM cache N KB (asked 4096)" */
static unsigned header_cache(const char *name)
{
    char p[256], line[600];
    snprintf(p, sizeof p, D "/%s/nds4nspire_log.txt.tns", name);
    FILE *f = fopen(p, "r");
    unsigned kb = 0, asked;
    while (f && fgets(line, sizeof line, f)) {
        char *q = strstr(line, "; ROM cache ");
        if (q && !strncmp(line, "H memory:", 9) && sscanf(q, "; ROM cache %u KB (asked %u)", &kb, &asked) != 2) kb = 0;
    }
    if (f) fclose(f);
    return kb;
}
static int log_has(const char *name, const char *text)
{
    char p[256];
    snprintf(p, sizeof p, D "/%s.log", name);
    return has_in(p, text);
}

void suite_run(void)
{
    CHECK(run("mkdir -p " D "/games && ln -sf " ROM " " D "/games/spirits_ds.nds.tns") == 0);
    unsigned need, jit, geom, cache;
    /* room to spare (malloc on the PC): the figure with the JIT and the skip, the cache as asked */
    CHECK(fe("plenty", 0) == 0);
    need_of("plenty", &need, &jit, &geom, &cache);
    printf("  the open needs %u KB more with the fast cpu (%u KB) and the geometry skip (%u KB)\n", need, jit, geom);
    CHECK(need > 10000 && jit > 2560 && geom >= 400 && geom <= 512 && cache == 4096);
    CHECK(header_cache("plenty") == 4096);
    CHECK(log_has("plenty", "geometry skip: on") && log_has("plenty", "jit: the game runs with the fast cpu"));
    struct { const char *name; unsigned free_kb, cache_kb; int geom_on, jit_on, dl_on; } c[] = {
        { "all",    0, 4096, 1, 1, 1 },   /* need + 4096: everything */
        { "c2600",  0, 2560, 1, 1, 1 },   /* need + 2600: the cache cut to the 256 KB step that fits */
        { "nodl",   0, 2304, 1, 1, 0 },   /* need + 2000: not 2 MB beside the display-list cache: without its 443 KB */
        { "c1024",  0, 1024, 1, 1, 0 },   /* need less the display lists + 1024: 1 MB and the skip */
        { "nogeom", 0, 1280, 0, 1, 0 },   /* the same + 1000: not even 1 MB beside the skip: the skip off, then 4096 cut to 1280 */
        { "nojit",  0, 0,    0, 0, 0 },   /* the same - 1000: without the fast cpu (its rest smaller by the JIT, larger by the
                                        * interpreter's full-size cache: the skip off too, 1 MB or a little more) */
    };
    need++;   /* (the line's KB are rounded down) */
    c[0].free_kb = need + 4096;
    c[1].free_kb = need + 2600;
    c[2].free_kb = need + 2000;
    CHECK(dl_kb >= 400 && dl_kb <= 512);
    need -= dl_kb;
    c[3].free_kb = need + 1024;
    c[4].free_kb = need + 1000;
    c[5].free_kb = need - 1000;
    for (unsigned i = 0; i < sizeof c / sizeof c[0]; i++) {
        CHECK(fe(c[i].name, c[i].free_kb) == 0);
        CHECK(!log_has(c[i].name, "script: FAILED"));
        unsigned n2, j2, g2, k2;
        need_of(c[i].name, &n2, &j2, &g2, &k2);
        unsigned hk = header_cache(c[i].name);
        printf("  %-7s %6u KB free: cache %u KB, skip %s, fast cpu %s, the open's rest %u KB\n", c[i].name, c[i].free_kb, hk,
               log_has(c[i].name, "geometry skip: on") ? "on" : "off",
               log_has(c[i].name, "jit: the game runs with the fast cpu") ? "on" : "off", n2);
        if (c[i].jit_on) {
            CHECK_EQ_U32(hk, c[i].cache_kb);
            CHECK(n2 + hk <= c[i].free_kb);
        } else
            CHECK(hk >= 1024 && n2 + hk <= c[i].free_kb);
        CHECK(log_has(c[i].name, "geometry skip: on") == c[i].geom_on);
        CHECK(log_has(c[i].name, "jit: the game runs with the fast cpu") == c[i].jit_on);
        CHECK(log_has(c[i].name, "memory: no room kept for the display-list cache") == !c[i].dl_on);
        if (c[i].cache_kb && c[i].cache_kb < 4096) CHECK(log_has(c[i].name, "memory: the ROM cache cut to"));
        if (!c[i].geom_on && c[i].jit_on) CHECK(log_has(c[i].name, "memory: no room for the geometry skip: it is off for this game"));
        if (!c[i].jit_on) CHECK(log_has(c[i].name, "memory: this game opens without the fast cpu"));
        CHECK(log_has(c[i].name, "game ended at frame"));
    }
    /* item 2: the read-ahead never changes what the game reads: a 64 KB cache (2 pages, many misses), every frame's hash
     * with it on and off (--no-ahead) the same; on, it read ahead */
    char cmd[1024];
    for (int on = 0; on < 2; on++) {
        snprintf(cmd, sizeof cmd, "mkdir -p " D "/ra%d && rm -f " D "/ra%d/* && : > " D "/ra%d.log && " NDSPIRE_BUILD_DIR "/pc/nds4nspire --exact-cpu --games " D
                 "/games --files " D "/ra%d --log " D "/ra%d.log --seen-help --game " D "/games/spirits_ds.nds.tns --no-savedb "
                 "--frameskip 1 --cache 64 --hashes %s --script tests/suites/fe_mem/frames.script 2>/dev/null",
                 on, on, on, on, on, on ? "" : "--no-ahead");
        CHECK(run(cmd) == 0);
    }
    CHECK(run("test $(grep -c '^fhash ' " D "/ra1.log) -ge 300") == 0);
    CHECK(run("grep '^fhash ' " D "/ra0.log > " D "/ra0.h && grep '^fhash ' " D "/ra1.log > " D "/ra1.h && cmp -s " D "/ra0.h " D "/ra1.h") == 0);
    CHECK(has_in(D "/ra0.log", "read ahead 0 calls"));
    CHECK(run("grep -Eq 'rom reads: [0-9]+ file calls, [0-9]+ KB; read ahead [1-9][0-9]* calls' " D "/ra1.log") == 0);
    if (run("grep -h 'rom reads:' " D "/ra0.log " D "/ra1.log | sed 's/^/  /'")) { }

    /* item 4: the exit reads the OS's file list again only when a name it shows went: a plain run keeps it (the
     * calculator's ~10 s saved); a state's copy a reset left on the calculator (usbdrive.st.tns, removed at the open)
     * is one: read again, modelled at 10,300 ms */
    CHECK(has_in(D "/plenty.log", "file list kept (no name it shows went)"));
    CHECK(has_in(D "/plenty.log", "last steps 0 virtual ms"));
    CHECK(run("mkdir -p " D "/stale && rm -f " D "/stale/* && : > " D "/stale/usbdrive.st.tns && : > " D "/stale.log && "
              NDSPIRE_BUILD_DIR "/pc/nds4nspire --exact-cpu --games " D "/games --files " D "/stale --log " D "/stale.log --seen-help --game " D
              "/games/spirits_ds.nds.tns --no-savedb --frameskip 1 --script tests/suites/fe_mem/open.script 2>/dev/null") == 0);
    CHECK(has_in(D "/stale.log", "file list read again (usbdrive.st.tns went): 10300 ms"));
    CHECK(has_in(D "/stale.log", "last steps 10299 virtual ms"));

    /* fe/ndspire: the program file was ndspire.tns (nds4nspire.tns before); fe/trim (2026-12-13): _NDSpire.tns
     * now. Its settings block is found by the path it runs from, whatever the name: a layout changed in one run is the
     * next run's, under all three names */
    static const char *const prog_names[3] = { D "/_NDSpire.tns", D "/ndspire.tns", D "/nds4nspire.tns" };
    for (int k = 0; k < 3; k++) {
        const char *prog = prog_names[k];
        char cmd2[1200];
        snprintf(cmd2, sizeof cmd2, "cp " D "/prog.tns %s", prog);
        CHECK(run(cmd2) == 0);
        for (int pass = 0; pass < 2; pass++) {
            snprintf(cmd2, sizeof cmd2, "mkdir -p " D "/nm && : > " D "/nm%d.log && " NDSPIRE_BUILD_DIR "/pc/nds4nspire --games " D "/games --files "
                     D "/nm --program %s --log " D "/nm%d.log --seen-help --game " D "/games/spirits_ds.nds.tns --no-savedb "
                     "--script tests/suites/fe_mem/%s.script 2>/dev/null", pass, prog, pass, pass ? "open" : "layout");
            CHECK(run(cmd2) == 0);
        }
        CHECK(has_in(D "/nm0.log", "settings: layout 0 "));
        CHECK(has_in(D "/nm1.log", "settings: layout 1 "));
        snprintf(cmd2, sizeof cmd2, "grep -aq 'nds4nspire settings 1' %s && tail -c 16 %s | grep -aq NDS4NCFG", prog, prog);
        CHECK(run(cmd2) == 0);
    }

    /* not even 1 MB beside the open without the JIT: the message, nothing opened */
    CHECK(fe("none", 9000) == 0);
    CHECK(log_has("none", "message: Not enough memory for this game") && !log_has("none", "game ended at frame"));
}
