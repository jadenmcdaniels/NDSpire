/* fe_games (make test-games): NSMB read in place, booted by the PC frontend (build/pc/nds4nspire --game, save
 * database ON, ROM streamed through the 4 MB page cache, frameskip 1) with tests/suites/noods_games/nsmb.keys; the
 * picture it shows for frames 3399 and 3699 (the 256x192 window at (32,24) of its 320x240 PNG) equals the headless
 * runner's frame for the same number, and those frames' hashes are the noods_games goldens. FE_API 3: the frontend
 * opens with the fast 3D rasteriser, so the headless side runs r3d=fast and the hashes are the fast goldens
 * (tests/suites/noods_games/ref_frames_fast.txt, docs/GOLDEN.md "Fast 3D rasteriser"). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include "check.h"

#define ROM NDSPIRE_GAMES_DIR "nsmb.nds"

static int run(const char *cmd)
{
    int r = system(cmd);
    return r == -1 ? -1 : WEXITSTATUS(r);
}

/* a program file with these settings (integ/r3: every block here says sndhle=0: the app's default is the sound HLE
 * on, mode 3, and these runs compare the frontend's frames with the headless runner's goldens, made with the game's own
 * driver, the headless default) */
static void program_file(const char *path, const char *text)
{
    FILE *f = fopen(path, "wb");
    size_t n = strlen(text);
    for (int i = 0; i < 3000; i++) fputc(i & 0xFF, f);
    fwrite(text, 1, n, f);
    for (size_t i = n; i < 4096; i++) fputc(0, f);
    unsigned char ft[16] = { 'N', 'D', 'S', '4', 'N', 'C', 'F', 'G', (unsigned char) n, (unsigned char) (n >> 8), 0, 0, 0, 16, 0, 0 };
    fwrite(ft, 1, 16, f);
    fclose(f);
}
/* the FAST CPU tile on (cpu_jit=1) */
static void program_jit_on(void)
{
    program_file("build/tests/fe_games/prog_jit.tns",
                 "nds4nspire settings 1\ncpu_jit=1\njit_mask=0\njit_state=OK\nhelp_seen=1\nsndhle=0\n");
}

void suite_run(void)
{
    char cmd[1024];
    CHECK(run("mkdir -p build/tests/fe_games/files build/shots/fe_games") == 0);
    remove("build/tests/fe_games/fe.log");
    program_file("build/tests/fe_games/prog_plain.tns", "nds4nspire settings 1\nsndhle=0\n");
    snprintf(cmd, sizeof cmd, NDSPIRE_BUILD_DIR "/pc/nds4nspire --exact-cpu --game " ROM " --files build/tests/fe_games/files --frameskip 1 "
             "--program build/tests/fe_games/prog_plain.tns --script tests/suites/fe_games/nsmb.script --shots build/shots/fe_games --log build/tests/fe_games/fe.log 2>/dev/null");
    CHECK(run(cmd) == 0);
    snprintf(cmd, sizeof cmd, NDSPIRE_BUILD_DIR "/pc/nds4nspire-headless " ROM " 3700 args=tests/suites/noods_games/nsmb.keys dump=3399+3699 "
             "out=build/tests/fe_games/h r3d=fast >build/tests/fe_games/h.txt 2>/dev/null");
    CHECK(run(cmd) == 0);
    CHECK(run("grep -q 'frame 3699 top=3f1fecf6 bottom=78d63ced' build/tests/fe_games/h.txt") == 0);
    CHECK(run("grep -q 'frame 3399 top=c3e2354a bottom=6e37a097' build/tests/fe_games/h.txt") == 0);
    /* the frontend really ran the fast mode, with its arena (app.c's line from nds_r3d_mode and r3df_ready) */
    CHECK(run("grep -qx '3d: FAST' build/tests/fe_games/fe.log") == 0);
    CHECK(run("python3 tests/suites/fe_games/cmp_shot.py build/shots/fe_games/nsmb_f3399.png build/tests/fe_games/h_f3399.ppm 0 32 24 >/dev/null") == 0);
    CHECK(run("python3 tests/suites/fe_games/cmp_shot.py build/shots/fe_games/nsmb_f3699.png build/tests/fe_games/h_f3699.ppm 0 32 24 >/dev/null") == 0);
    /* the save database gave NSMB its 8 KB EEPROM (NooDS alone guesses 64 KB) and the battery save was written */
    CHECK(run("test $(stat -c %s build/tests/fe_games/files/nsmb.nds.sav.tns) = 8192") == 0);
    CHECK(run("grep -q 'open .*nsmb.nds (save db 1)' build/tests/fe_games/fe.log") == 0);

    /* FE_API 4: the FAST CPU on (a program file whose settings say cpu_jit=1; fe/trim: always, no tile; the run above has --exact-cpu): the frontend opens NSMB with
     * NDS_OPT_JIT, and every frame it is handed equals the headless runner's slices=1 jit=1 frame (top screen, frames
     * 1..1200), which differ from the exact-mode frames somewhere */
    program_jit_on();
    remove("build/tests/fe_games/jit.log");
    /* (a folder of its own: the run above wrote NSMB's battery save, which a boot would load and play differently) */
    CHECK(run("mkdir -p build/tests/fe_games/files_jit") == 0);
    remove("build/tests/fe_games/files_jit/nsmb.nds.sav.tns");
    snprintf(cmd, sizeof cmd, NDSPIRE_BUILD_DIR "/pc/nds4nspire --game " ROM " --files build/tests/fe_games/files_jit --frameskip 1 --hashes "
             "--program build/tests/fe_games/prog_jit.tns --script tests/suites/fe_games/nsmb_jit.script "
             "--shots build/shots/fe_games --log build/tests/fe_games/jit.log 2>/dev/null");
    CHECK(run(cmd) == 0);
    CHECK(run("grep -q '^jit: the game runs with the fast cpu' build/tests/fe_games/jit.log") == 0);
    CHECK(run("grep -q '^jit: on: ARM9 arena' build/tests/fe_games/jit.log") == 0);
    CHECK(run("grep -aqx 'jit_state=OK' build/tests/fe_games/prog_jit.tns") == 0);
    /* (spusilent=1: the frontend runs silent, no sound device here; dec11 loose timing makes that the SPU's silent
     *  mode 2, whose sparse event is a slice timing of its own, so the runner is silent too) */
    snprintf(cmd, sizeof cmd, NDSPIRE_BUILD_DIR "/pc/nds4nspire-headless " ROM " 1201 args=tests/suites/noods_games/nsmb.keys slices=1 jit=1 "
             "spusilent=1 r3d=fast hash=all >build/tests/fe_games/hj.txt 2>/dev/null");
    CHECK(run(cmd) == 0);
    snprintf(cmd, sizeof cmd, NDSPIRE_BUILD_DIR "/pc/nds4nspire-headless " ROM " 1201 args=tests/suites/noods_games/nsmb.keys r3d=fast "
             "hash=all >build/tests/fe_games/he.txt 2>/dev/null");
    CHECK(run(cmd) == 0);
    CHECK(run("python3 -I -c \"import re\n"
              "def h(p, pat):\n"
              "    d = {}\n"
              "    for l in open(p):\n"
              "        m = re.match(pat, l)\n"
              "        if m and m.group(2) != '-': d[int(m.group(1))] = m.group(2)\n"
              "    return d\n"
              "fe = h('build/tests/fe_games/jit.log', r'fhash (\\d+) top=(\\S+)')\n"
              "j = h('build/tests/fe_games/hj.txt', r'frame (\\d+) top=(\\S+)')\n"
              "e = h('build/tests/fe_games/he.txt', r'frame (\\d+) top=(\\S+)')\n"
              "n = [f for f in fe if f in j]\n"
              "bad = [f for f in n if fe[f] != j[f]]\n"
              "dif = [f for f in n if f in e and fe[f] != e[f]]\n"
              "print('nsmb jit: %d frames compared, %d differ; %d differ from exact mode' % (len(n), len(bad), len(dif)))\n"
              "assert len(n) >= 1100 and not bad and dif\n\"") == 0);

    /* geom2 (FE_API 6): the geometry skip, always on, with the FAST CPU and frameskip 1/3 to frame 1500 (the opening
     * cutscene): every frame handed out equals the same run without it (--no-geomskip), and it skipped */
    for (int g = 0; g < 2; g++) {
        static const char *const dir[2] = { "files_gs1", "files_gs0" };
        snprintf(cmd, sizeof cmd, "mkdir -p build/tests/fe_games/%s && rm -f build/tests/fe_games/%s/nsmb.nds.sav.tns "
                 "build/tests/fe_games/%s.log", dir[g], dir[g], dir[g]);
        CHECK(run(cmd) == 0);
        program_jit_on();
        snprintf(cmd, sizeof cmd, NDSPIRE_BUILD_DIR "/pc/nds4nspire --game " ROM " --files build/tests/fe_games/%s --frameskip 3 --hashes %s"
                 "--program build/tests/fe_games/prog_jit.tns --script tests/suites/fe_games/nsmb_geom.script "
                 "--log build/tests/fe_games/%s.log 2>/dev/null", dir[g], g ? "--no-geomskip " : "", dir[g]);
        CHECK(run(cmd) == 0);
    }
    CHECK(run("grep -q '^geometry skip: on' build/tests/fe_games/files_gs1.log") == 0);
    CHECK(run("grep -Eq '^geometry skip: [1-9][0-9]* of [0-9]+ 3D frames left unbuilt' build/tests/fe_games/files_gs1.log") == 0);
    CHECK(run("grep -q '^geometry skip: off (not asked)' build/tests/fe_games/files_gs0.log") == 0);
    CHECK(run("grep -q '^jit: the game runs with the fast cpu' build/tests/fe_games/files_gs1.log") == 0);
    CHECK(run("grep '^fhash ' build/tests/fe_games/files_gs1.log > build/tests/fe_games/gs1.h && "
              "grep '^fhash ' build/tests/fe_games/files_gs0.log > build/tests/fe_games/gs0.h && "
              "test $(wc -l < build/tests/fe_games/gs1.h) -ge 1500 && cmp -s build/tests/fe_games/gs1.h build/tests/fe_games/gs0.h") == 0);
    CHECK(run("test $(grep -c 'top=[0-9a-f]' build/tests/fe_games/gs1.h) -ge 450") == 0);
}
