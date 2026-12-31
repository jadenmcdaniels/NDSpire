/* fe_sound: USB sound end to end through the PC frontend (build/pc/nds4nspire) and its fake USB audio adapter
 * (src/app/dev/dev_host.c: the nspire-usbaudio driver's ua_* calls, its own pcm.c, completions only in the OS's
 * sleeps and interrupt windows), on delve.nds (free homebrew, music from boot, read in place through a symlink).
 *   full    full speed, 48 kHz: what reached the device equals the core's PCM (the headless runner's WAV of the same
 *           frames) after the volume and the resampler, byte for byte (devcmp.py, a separate implementation);
 *           non-silent; quit from the menus (QUIT) leaves the fake OS nothing (registered, pipes,
 *           transfers, queued, callbacks all 0)
 *   slow    1.6 emulated frames a second: Auto silent (nothing taken), On plays what there is (still byte-exact),
 *           underruns are silence, the game never waits for the device; Off: nothing more taken
 *   plug    the adapter plugged in the menu, out mid-game, in again at 44.1 kHz; a callback stuck at the quit:
 *           the bounded stop gives up and the calculator would restart (gpSP's rule)
 *   quiet   a save state pressed while the USB tree is busy waits until it is quiet (>= 3 s), one pressed while it
 *           never is goes ahead after 10 s, the settings at a menu's close wait too; no write while busy
 *   replug  an adapter in before the driver registered (Sound off at the start): "unplug and plug it in again",
 *           and after that it plays
 * spu3 (FE_API 7, the core silent when nothing can play it):
 *   sil/mix no adapter at the open: the core silent (the logger's header says so), every frame's hash equal to a run
 *           with the adapter in at the list (mixing); the logger's spu bucket smaller
 *   midplug plugged in at frame 100: the core mixes from the next frame; what reached the device equals, byte for
 *           byte, the headless runner's PCM with spumix at that frame, which equals the PCM of a run that mixed all
 *           along from there on
 *   menuoff Sound Off in the menu: silent from there; Restart game keeps it (no reopen)
 *   resetmix plugged in mid-game, then Restart game: mixing goes on (no reopen)
 *   ringfail the ring cannot be had (--fail-ring): the game stays silent, said once */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include "check.h"

#define D "build/tests/fe_sound"
#define S "tests/suites/fe_sound/"
#define FE NDSPIRE_BUILD_DIR "/pc/nds4nspire --exact-cpu --games " D "/games --files " D "/files --no-savedb --frameskip 1 --seen-help "
#define CLEAN "fake usb at exit: registered 0 pipes 0 transfers 0 queued 0 callbacks 0"

static int run(const char *cmd) { int r = system(cmd); return r == -1 ? -1 : WEXITSTATUS(r); }

/* one frontend run with its own fresh log (the frontend appends to --log) */
static int fe(const char *name, const char *args)
{
    char cmd[800];
    snprintf(cmd, sizeof cmd, ": > " D "/%s.log && " FE "%s --log " D "/%s.log --script " S "%s.script >/dev/null 2>&1",
             name, args, name, name);
    return run(cmd);
}
static int has(const char *log, const char *text)
{
    char cmd[600];
    snprintf(cmd, sizeof cmd, "grep -qF -- '%s' " D "/%s.log", text, log);
    return run(cmd) == 0;
}
/* dec12-pace: the two logs' "fhash" lines frame by frame: equal where both drew the frame; *left_out: the frames only
 * one drew (Off while USB sound plays is automatic with a floor of 1, gpSP skip_for_sound: a late frame's picture is
 * left out). 0 when a drawn frame differs, the frames do not line up or one run has more than one frame more. */
static int same_drawn_frames(const char *a, const char *b, unsigned *left_out)
{
    char pa[256], pb[256], la[160], lb[160];
    snprintf(pa, sizeof pa, D "/%s.log", a);
    snprintf(pb, sizeof pb, D "/%s.log", b);
    FILE *fa = fopen(pa, "r"), *fb = fopen(pb, "r");
    int ok = fa && fb;
    *left_out = 0;
    while (ok) {
        int ga = 0, gb = 0;
        while (fgets(la, sizeof la, fa)) if (!strncmp(la, "fhash ", 6)) { ga = 1; break; }
        while (fgets(lb, sizeof lb, fb)) if (!strncmp(lb, "fhash ", 6)) { gb = 1; break; }
        if (!ga || !gb) {   /* (one run may go a frame further before the script's quit) */
            int extra = 0;
            FILE *rest = ga ? fa : gb ? fb : NULL;
            if (rest) {
                extra = 1;
                while (fgets(la, sizeof la, rest)) extra += !strncmp(la, "fhash ", 6);
            }
            ok = extra <= 1;
            break;
        }
        unsigned fa_no, fb_no;
        char ta[40], tb[40];
        if (sscanf(la, "fhash %u top=%39s", &fa_no, ta) != 2 || sscanf(lb, "fhash %u top=%39s", &fb_no, tb) != 2 ||
            fa_no != fb_no) { ok = 0; break; }
        if (!strcmp(ta, "-") != !strcmp(tb, "-")) (*left_out)++;
        else if (strcmp(la, lb)) ok = 0;
    }
    if (fa) fclose(fa);
    if (fb) fclose(fb);
    return ok;
}

static unsigned count(const char *log, const char *text)
{
    char cmd[600], line[64];
    unsigned n = 0;
    snprintf(cmd, sizeof cmd, "grep -cF -- '%s' " D "/%s.log", text, log);
    FILE *p = popen(cmd, "r");
    if (p && fgets(line, sizeof line, p)) n = (unsigned) strtoul(line, NULL, 10);
    if (p) pclose(p);
    return n;
}
static FILE *open_log(const char *log)
{
    char path[256];
    snprintf(path, sizeof path, D "/%s.log", log);
    return fopen(path, "r");
}
/* the nth (0-based; -1 the last) "fake usb: ..." counter line's raw frames and underrun frames */
static void usb_line(const char *log, int nth, unsigned *raw, unsigned *under)
{
    char line[1024];
    FILE *f = open_log(log);
    int k = 0;
    *raw = *under = ~0u;
    while (f && fgets(line, sizeof line, f)) {
        const char *b = strstr(line, " raw "), *u = strstr(line, " completions, ");
        if (!strstr(line, "fake usb: ") || !b || !u) continue;
        if (nth < 0 || k == nth) {
            sscanf(b, " raw %u frames", raw);
            sscanf(u, " completions, %u underrun", under);
        }
        k++;
    }
    if (f) fclose(f);
}
/* the last "audio: device rate R from core frame N" before the line 'until' (NULL: the end): N, the resampler's start
 * for the reference */
static unsigned rate_start(const char *log, const char *until)
{
    char line[512];
    unsigned n = 0, rr, nn;
    FILE *f = open_log(log);
    while (f && fgets(line, sizeof line, f) && !(until && strstr(line, until)))
        if (sscanf(line, "audio: device rate %u from core frame %u", &rr, &nn) == 2 && rr) n = nn;
    if (f) fclose(f);
    return n;
}
static const char *dev_ref = "core.wav";   /* spu3: the reference PCM (midplug: the headless runner's spumix run) */
static void devcmp(const char *raw, unsigned rate, unsigned start, unsigned *segs, unsigned *matched,
                   unsigned *total, unsigned *unmatched, unsigned *rms)
{
    char cmd[600], line[256] = "";
    snprintf(cmd, sizeof cmd, "python3 -I " S "devcmp.py " D "/%s " D "/%s %u 14 %u", dev_ref, raw, rate, start);
    *segs = *matched = *total = *unmatched = *rms = ~0u;
    FILE *p = popen(cmd, "r");
    if (p && fgets(line, sizeof line, p))
        sscanf(line, "segments %u matched %u of %u unmatched %u rms %u", segs, matched, total, unmatched, rms);
    if (p) pclose(p);
    printf("  %s at %u Hz from core frame %u: %s", raw, rate, start, line);
}
static unsigned virtual_ms(const char *log)
{
    char line[256];
    unsigned a, b, ms = 0;
    FILE *f = open_log(log);
    while (f && fgets(line, sizeof line, f))
        if (sscanf(line, "exit after %u presents, %u virtual ms", &a, &b) == 2) ms = b;
    if (f) fclose(f);
    return ms;
}

/* spu3 (fast-model, 2026-12-13): the core's mixed samples from the PC frontend's exit line "sound: the core mixed N
 * samples" (src/app/platform_host.c; the host builds' counter in src/noods/core/io/spu.cpp); ~0 when absent */
static unsigned long long mixed_samples(const char *log)
{
    char line[256];
    unsigned long long n = ~0ull, v;
    FILE *f = open_log(log);
    while (f && fgets(line, sizeof line, f))
        if (sscanf(line, "sound: the core mixed %llu samples", &v) == 1) n = v;
    if (f) fclose(f);
    return n;
}

/* spu3: the frame in the log line "sound: the core mixes after frame F (r)" (~0u: none), and r */
static unsigned switch_frame(const char *log, const char *what, int *r)
{
    char line[256], pat[64];
    unsigned f = ~0u;
    snprintf(pat, sizeof pat, "sound: the core %s after frame %%u (%%d)", what);
    FILE *fp = open_log(log);
    while (fp && fgets(line, sizeof line, fp))
        if (f == ~0u && sscanf(line, pat, &f, r) == 2) break;
    if (fp) fclose(fp);
    return f;
}
/* spu3: the logger's mean ms per game frame of one bucket (tools/proflog.py's table), x1000 */
static unsigned bucket_us(const char *files, const char *bucket)
{
    char cmd[400], line[512];
    unsigned v = ~0u;
    snprintf(cmd, sizeof cmd, "python3 tools/proflog.py " D "/%s/nds4nspire_log.txt.tns", files);
    FILE *p = popen(cmd, "r");
    while (p && fgets(line, sizeof line, p)) {
        char name[32];
        double mean;
        if (sscanf(line, " %31s %lf", name, &mean) == 2 && !strcmp(name, bucket)) { v = (unsigned) (mean * 1000.0 + 0.5); break; }
    }
    if (p) pclose(p);
    return v;
}
static void spu3_cases(void)
{
    unsigned segs, matched, total, unmatched, rms, raw, under, raw2;
    int r = 99;
    /* no adapter at the open: silent; every frame equal to a mixing run's (delve captures nothing) */
    /* The real logger preserves previous sessions. Measure only this test run. */
    remove(D "/sil/nds4nspire_log.txt.tns");
    remove(D "/mix/nds4nspire_log.txt.tns");
    /* logger-off: the buckets (and part B's D lines) only with the settings key proflog=1 */
    {
        FILE *pf = fopen(D "/prof.tns", "wb");
        const char *t = "nds4nspire settings 1\nproflog=1\nhelp_seen=1\n";
        size_t n = strlen(t);
        for (int i = 0; i < 3000; i++) fputc((i * 37 + 11) & 0xFF, pf);
        fwrite(t, 1, n, pf);
        for (size_t i = n; i < 4096; i++) fputc(0, pf);
        unsigned char ft[16] = { 'N', 'D', 'S', '4', 'N', 'C', 'F', 'G', (unsigned char) n, 0, 0, 0, 0, 16, 0, 0 };
        fwrite(ft, 1, 16, pf);
        fclose(pf);
    }
    CHECK(run("cp " D "/prof.tns " D "/prof2.tns") == 0);
    CHECK(fe("sil", "--hashes --files " D "/sil --program " D "/prof.tns") == 0);
    CHECK(fe("mix", "--hashes --files " D "/mix --program " D "/prof2.tns") == 0);
    /* part B over the fake adapter: the D usb lines of the mixing run count its windows or sleeps, completions, the
     * core's frames, the resampled ones the ring and the device took, the ring's lowest fill and the rate; the silent
     * run's are all 0 but the rate (no adapter) */
    CHECK(run("python3 -I -c \"import sys\n"
              "sys.path.insert(0, 'tools')\n"
              "import proflog\n"
              "m, = proflog.read_runs('" D "/mix/nds4nspire_log.txt.tns')\n"
              "q, = proflog.read_runs('" D "/sil/nds4nspire_log.txt.tns')\n"
              "assert not m['bad'] and not q['bad']\n"
              "u = proflog.diag_sums(m['intervals'])['usb']\n"
              "v = proflog.diag_sums(q['intervals'])['usb']\n"
              "print('mix', u, 'sil', v)\n"
              "assert u['rate'] == 48000 and u['comp'] > 100 and u['win'] + u['sleeps'] > 0, u\n"
              "assert u['core'] > 300000 and u['res'] > u['core'] and u['taken'] > 0 and u['dev_ms'] > 0, u\n"
              "assert 0 <= u['ringmin'] < 48000 * 200 // 1000, u\n"
              "assert v['comp'] == v['core'] == v['res'] == v['dev_ms'] == 0 and v['ringmin'] == -1, v\n\" > " D "/diag_usb.txt") == 0);
    CHECK(!has("sil", "script: FAILED") && !has("mix", "script: FAILED"));
    CHECK(has("sil", "core mixing 0") && has("mix", "core mixing 1"));
    CHECK(run("grep -aq '^H sound: silent mode' " D "/sil/nds4nspire_log.txt.tns") == 0);
    CHECK(run("grep -aq '^H sound: mixing' " D "/mix/nds4nspire_log.txt.tns") == 0);
    CHECK(count("sil", "fhash ") >= 600);
    {   /* (dec12-pace: equal where both drew; the mixing run, sound playing, may leave out a late frame's picture) */
        unsigned left_out;
        CHECK(same_drawn_frames("sil", "mix", &left_out));
        printf("  spu3: %u of the frames drawn in one of the two runs only\n", left_out);
        CHECK(left_out < 20);   /* (7: pacer.c skip_saves; 179 without it, 1 in 2 from frame 243) */
    }
    unsigned us = bucket_us("sil", "spu"), um = bucket_us("mix", "spu");
    printf("  spu3: the logger's spu bucket, silent %u us a frame, mixing %u us\n", us, um);
    CHECK(us != ~0u && um != ~0u);
    /* Silent mode does less SPU work: the samples the core mixed (a count, the same at any machine load; the spu
     * bucket's wall time above, silent < half of mixing, failed once at load ~20: 0.11 vs 0.09 ms). The mixing run
     * mixes every sample (32,768 a second: 547 a game frame); the silent run none. */
    {
        unsigned long long ns = mixed_samples("sil"), nm = mixed_samples("mix");
        unsigned fr = count("mix", "fhash ");
        printf("  spu3: mixed samples, silent %llu, mixing %llu (%u frames)\n", ns, nm, fr);
        CHECK(ns != ~0ull && nm != ~0ull);
        CHECK(ns == 0);
        CHECK(fr >= 600 && nm >= 540ull * fr && nm <= 560ull * fr);
    }
    /* plugged in mid-game: mixing from the next frame, the device's stream the core's PCM from there */
    CHECK(fe("midplug", "") == 0);
    CHECK(!has("midplug", "script: FAILED"));
    unsigned f = switch_frame("midplug", "mixes", &r);
    CHECK(f >= 100 && f < 110 && r == 0);
    {
        char cmd[400];
        snprintf(cmd, sizeof cmd, NDSPIRE_BUILD_DIR "/pc/nds4nspire-headless " NDSPIRE_TESTROMS_DIR "delve.nds 1000 "
                 "wav=" D "/mid.wav quiet=1 spusilent=1 spumix=%u >/dev/null 2>&1", f);
        CHECK(run(cmd) == 0);
    }
    /* the headless runner's PCM after the switch is the mixing run's (core.wav) from that sample on, byte for byte */
    CHECK(run("python3 -I -c \"import sys\n"
              "def p(n):\n d=open(n,'rb').read(); return d[d.index(b'data')+8:]\n"
              "a=p('" D "/core.wav'); b=p('" D "/mid.wav'); k=a.find(b[:4096])\n"
              "sys.exit(not (k > 0 and k % 4 == 0 and len(b) > 400000 and a[k:k+len(b)] == b))\"") == 0);
    dev_ref = "mid.wav";
    devcmp("midplug.raw", 48000, rate_start("midplug", NULL), &segs, &matched, &total, &unmatched, &rms);
    dev_ref = "core.wav";
    CHECK_EQ_U32(unmatched, 0);
    CHECK(matched == total && total >= 400000 && segs == 1 && rms >= 300);
    /* Sound Off in the menu: silent from there; Restart game keeps it */
    CHECK(fe("menuoff", "") == 0);
    CHECK(!has("menuoff", "script: FAILED"));
    CHECK(has("menuoff", "core mixing 1"));
    CHECK(switch_frame("menuoff", "is silent", &r) != ~0u && r == 0);
    CHECK(has("menuoff", "reset: 0") && !has("menuoff", "(reopening)"));
    CHECK(!has("menuoff", "sound: the core mixes"));
    /* plugged in mid-game, then Restart game: still mixing, the device fed */
    CHECK(fe("resetmix", "") == 0);
    CHECK(!has("resetmix", "script: FAILED"));
    CHECK(switch_frame("resetmix", "mixes", &r) != ~0u && r == 0);
    CHECK(has("resetmix", "reset: 0") && !has("resetmix", "(reopening)"));
    usb_line("resetmix", 0, &raw, &under);
    usb_line("resetmix", 1, &raw2, &under);
    CHECK(raw != ~0u && raw2 != ~0u && raw2 > raw + 150000);   /* 300 frames after the reset: ~260,000 at 48 kHz */
    /* the ring cannot be had: silent, said once */
    CHECK(fe("ringfail", "--fail-ring") == 0);
    CHECK(!has("ringfail", "script: FAILED"));
    CHECK(switch_frame("ringfail", "mixes", &r) != ~0u && r == -3);
    CHECK_EQ_U32(count("ringfail", "osd: No memory for sound: this game stays silent"), 1);
    CHECK_EQ_U32(count("ringfail", "sound: the core mixes after frame"), 1);
}

void suite_run(void)
{
    unsigned segs, matched, total, unmatched, rms, raw, under, raw2, under2;
    CHECK(run("mkdir -p " D "/games " D "/files && ln -sf " NDSPIRE_TESTROMS_DIR "delve.nds " D
              "/games/delve.nds.tns") == 0);
    run("mv -f " D "/files/delve.nds.st1.tns " D "/old_state.bin 2>/dev/null");
    /* the core's own PCM for the same frames (no input in any run) */
    CHECK(run(NDSPIRE_BUILD_DIR "/pc/nds4nspire-headless " NDSPIRE_TESTROMS_DIR "delve.nds 1300 wav=" D "/core.wav "
              "quiet=1 >/dev/null 2>&1") == 0);

    /* ---- full speed ---- */
    CHECK(fe("full", "") == 0);
    CHECK(!has("full", "script: FAILED"));
    CHECK(has("full", "core mixing 1"));             /* review-fe2 N6: the adapter was in at the open */
    CHECK(has("full", "3d: FAST"));                  /* FE_API 3: every open asks for the fast 3D rasteriser */
    CHECK(has("full", "sound: setup -> streaming (0d8c:0014, 48000 Hz)"));
    CHECK(has("full", "sound: playing (setting 2"));
    devcmp("full.raw", 48000, rate_start("full", NULL), &segs, &matched, &total, &unmatched, &rms);
    CHECK_EQ_U32(unmatched, 0);
    CHECK(matched == total && total >= 800000);   /* ~17 s of the game's 20 s at 48 kHz */
    CHECK(segs >= 1 && segs <= 2);
    CHECK(rms >= 300);                             /* music, not silence */
    usb_line("full", 0, &raw, &under);
    CHECK(raw == total);
    CHECK(under < 4800);                           /* the start's priming only: < 0.1 s of silence in 17 s */
    CHECK(has("full", CLEAN));
    CHECK(has("full", "writes while busy 0"));
    CHECK(has("full", "sound ring at exit: 0"));      /* review-fe2 N7: the ring freed after the retire */
    CHECK(run("grep -q 'exit: clean' " D "/files/nds4nspire_usb.txt.tns") == 0);

    /* ---- slow: Auto, On, Off ---- */
    CHECK(fe("slow", "--cost 20000") == 0);
    CHECK(!has("slow", "script: FAILED"));
    CHECK(!has("slow", "sound: playing (setting 2"));
    usb_line("slow", 0, &raw, &under);
    CHECK_EQ_U32(raw, 0);                          /* Auto under 90%: nothing played */
    /* mix-gate: ... and the core mixes on (the adapter stays set up, its driver streams silence: devices_sound_ready);
     * a silent core there would speed the game up and unmute it, a loop (app.c audio_flag's comment) */
    CHECK(run("awk '/core mixing 1/ {o=NR} /sound: the core is silent after frame/ && !q {q=NR} /mark auto/ {a=NR} "
              "END {exit !(o && a > o && (!q || q > a))}' " D "/slow.log") == 0);
    CHECK(has("slow", "sound: playing (setting 1"));
    usb_line("slow", 1, &raw, &under);
    CHECK(raw > 20000 && raw != ~0u);              /* On: what there is */
    CHECK(under > 30000 && under != ~0u);          /* ... and silence in between (underruns) */
    devcmp("slow.raw", 44100, rate_start("slow", "sound: playing (setting 1"), &segs, &matched, &total, &unmatched, &rms);
    CHECK_EQ_U32(unmatched, 0);                    /* what it played is the game's sound, exactly */
    CHECK(has("slow", "sound: silent (setting 0"));
    usb_line("slow", 2, &raw2, &under2);
    CHECK(raw2 >= raw && raw2 - raw < 2000);       /* Off: nothing more (what was queued at the switch) */
    /* never blocked by the device: 120 frames at 20000 ticks each = 73 s of virtual time, plus the menus */
    CHECK(virtual_ms("slow") > 70000 && virtual_ms("slow") < 90000);
    CHECK(has("slow", "reset: 0"));                 /* follow-up 6a: nds_core_reset when nothing changed, no reopen */
    CHECK(!has("slow", "(reopening)"));
    CHECK(has("slow", CLEAN));

    /* ---- hot-plug and a stuck callback at the quit ---- */
    CHECK(fe("plug", "") == 0);
    CHECK(!has("plug", "script: FAILED"));
    CHECK(has("plug", "core mixing 0"));             /* review-fe2 N6: no adapter at the open: no mixing */
    CHECK(has("plug", "sound: the core mixes after frame"));   /* spu3: plugged in the menu: mixing from the game's next frame */
    CHECK(!has("plug", "plays after Reset game"));
    CHECK(has("plug", "sound: setup -> streaming (0d8c:0014, 48000 Hz)"));
    CHECK(has("plug", "sound: streaming -> gone"));
    CHECK(has("plug", "osd: USB sound disconnected"));
    /* mix-gate: pulled out mid-game: silent from the frame audio_pump sees the device gone (no frame between); in
     * again: mixing again (before: an adapter once set up counted for the session, one switch only) */
    CHECK_EQ_U32(count("plug", "sound: the core mixes after frame"), 2);
    CHECK_EQ_U32(count("plug", "sound: the core is silent after frame"), 1);
    CHECK(run("awk '/fake usb: adapter pulled out/ {g=NR} /audio: device rate 0 from/ && g && !z {z=NR} "
              "/sound: the core is silent after frame/ {q=NR} /sound: the core mixes after frame/ {if (q) m=NR} "
              "/audio: device rate 44100 from/ && !a {a=NR} /^fhash / {if (z && !q) f++} "
              "END {exit !(g && z > g && q == z + 1 && a > q && m == a + 1 && !f)}' " D "/plug.log") == 0);
    CHECK(has("plug", "sound: setup -> streaming (0d8c:0014, 44100 Hz)"));
    CHECK(has("plug", "audio: device rate 44100 from core frame"));
    CHECK(has("plug", "reset: 0"));                 /* spu3: the core mixes already: the reset keeps it, no reopen */
    CHECK(!has("plug", "(reopening)"));
    CHECK(has("plug", "exit: USB shutdown timed out at USB sound: the calculator restarts"));
    CHECK(has("plug", "fake usb at exit: registered 1 pipes 0 transfers 0 queued 0 callbacks 1"));
    CHECK(has("plug", "sound ring at exit: 1"));      /* ... and kept when the stop timed out */

    /* ---- review-fe2 N1: plugged in during a game at 1 frame a second ---- */
    CHECK(fe("slowplug", "--cost 32768") == 0);
    CHECK(!has("slowplug", "script: FAILED"));
    CHECK(has("slowplug", "osd: USB: connecting..."));
    CHECK(has("slowplug", "sound: OS time in one burst"));
    {   /* streaming before frame 12 (7 s after the plug), and no write went ahead during the set-up */
        char cmd[400];
        snprintf(cmd, sizeof cmd, "awk '/setup -> streaming/ {s=NR} /mark twelve/ {m=NR} END {exit !(s && m && s < m)}' "
                 D "/slowplug.log");
        CHECK(run(cmd) == 0);
    }
    CHECK(!has("slowplug", "went ahead after"));
    /* review-fe3 F6: the message on the screen before each burst, the pacing reset after it (no frameskip change) */
    CHECK(run("awk '/osd: USB/ {m=1; s=0} /osd shown at frame/ && m {s=1} /OS time in one burst/ {b++; if (s) ok++; m=0} "
              "/pacer: resync after a USB burst/ {r++} END {exit !(b == 2 && ok == 2 && r == 2)}' " D "/slowplug.log") == 0);
    CHECK(run("awk '/pacer: resync after a USB burst/ {n=3; next} n > 0 && /^frameskip/ {bad=1} n > 0 && /^pad|^pen/ {} "
              "/frame/ && n > 0 {n--} END {exit bad}' " D "/slowplug.log") == 0);
    CHECK(has("slowplug", "state save slot 1: 0"));
    CHECK(has("slowplug", CLEAN));

    /* ---- review-fe3 F2, F3: the burst's ends ---- */
    CHECK(fe("burst", "--cost 32768") == 0);
    CHECK(!has("burst", "script: FAILED"));
    {
        char cmd[900];
        snprintf(cmd, sizeof cmd, "awk '/mark key/ {p=1} /mark empty/ {p=2} /mark clock/ {p=3} "
                 "/OS time in one burst/ { n=$0; sub(/.*burst: /, \"\", n); t=n+0; "
                 "if (p==1 && /ended by a key/ && t>=45 && t<=55) k=1; "
                 "if (p==2 && /ended by the port went empty/ && t>=35 && t<=45) e=1; "
                 "if (p==3 && /ended by its sleeps. cap/ && t==700) c=1 } "
                 "END {exit !(k && e && c)}' " D "/burst.log");
        CHECK(run(cmd) == 0);
    }
    CHECK(has("burst", CLEAN));

    /* ---- review-fe3 F4: Sound Off: an adapter costs nothing; Sound on: its set-up starts ---- */
    CHECK(fe("soundoff", "--cost 32768") == 0);
    CHECK(!has("soundoff", "script: FAILED"));
    {
        char cmd[600];
        snprintf(cmd, sizeof cmd, "awk '/mark off/ {p=1} /mark on/ {p=2} "
                 "p==1 && (/one burst/ || /connecting/ || /-> setup/) {bad=1} "
                 "p==2 && /setup -> streaming/ {ok=1} END {exit !(ok && !bad)}' " D "/soundoff.log");
        CHECK(run(cmd) == 0);
    }
    CHECK(has("soundoff", CLEAN));

    /* ---- review-fe3 F7: the abort path touches no heap ---- */
    CHECK(fe("abort", "") == 0);
    CHECK(has("abort", "after the abort path: registered 0 pipes 0 ring 1"));
    CHECK(!has("abort", "exit trail: abort"));

    /* ---- deferred writes ---- */
    CHECK(run("head -c 3000 /dev/urandom > " D "/program.tns") == 0);
    CHECK(fe("quiet", "--program " D "/program.tns") == 0);
    CHECK(!has("quiet", "script: FAILED"));
    CHECK(has("quiet", "usb quiet: a save state waits ("));
    {   /* the first written 3 s or more after the plug, the second only when it went ahead after 10 s */
        char line[512];
        unsigned ms, first = 0, n = 0;
        FILE *f = open_log("quiet");
        while (f && fgets(line, sizeof line, f))
            if (sscanf(line, "usb quiet: a save state written after %u ms", &ms) == 1 && !n++) first = ms;
        if (f) fclose(f);
        CHECK(n >= 2);
        CHECK(first >= 2900 && first < 4000);
    }
    CHECK(has("quiet", "usb quiet: a save state went ahead after 10"));
    /* review-ui U5: the state forced after the 10 s wait, its picture not: held until the tree is quiet, then written */
    CHECK(run("awk '/a save state went ahead after/ {f=1} f && /^thumbs:/ && !t {t=$0} "
              "END {exit !(t ~ /held until USB is quiet/)}' " D "/quiet.log") == 0);
    CHECK(run("awk '/a save state went ahead after/ {f=1} f && /held until USB is quiet/ {h=1} "
              "h && /^thumbs: the held pictures to .*: 0$/ {w=1} END {exit !w}' " D "/quiet.log") == 0);
    /* (written when quiet: the busy-write counter below stays 0) */
    CHECK_EQ_U32(count("quiet", "state save slot 1: 0"), 2);
    CHECK(has("quiet", "usb quiet: the settings written after"));
    CHECK(has("quiet", "busy screen: Waiting for USB to settle..."));   /* review-fe2 N4: the wait is on the screen */
    CHECK(has("quiet", "writes while busy 0"));
    CHECK(run("test -s " D "/files/delve.nds.st1.tns") == 0);
    CHECK(has("quiet", CLEAN));

    /* ---- review-fe2 N2: a held save state keeps its slot, finishes before a load / the menu / the game's end ---- */
    run("mv -f " D "/files/delve.nds.st2.tns " D "/old_state2.bin 2>/dev/null");
    CHECK(fe("held", "") == 0);
    CHECK(!has("held", "script: FAILED"));
    {   /* A: held for slot 1, the slot moved to 2 meanwhile: written to slot 1 only. B: finished (slot 2) before the
         * load, then the load. C: finished before the menu. After the next game's start: nothing. */
        char cmd[1200];
        snprintf(cmd, sizeof cmd, "awk '"
                 "/mark A/ {p=\"A\"} /mark B/ {p=\"B\"} /mark C/ {p=\"C\"} /mark end/ {p=\"E\"} /mark two/ {p=\"T\"} "
                 "/state save slot/ {n[p]++} /state save slot 1: 0/ && p==\"A\" {a1++} "
                 "/finished before a state load/ && p==\"B\" {fl=NR} /state load slot 2/ && p==\"B\" {ld=NR} "
                 "/state save slot 2: 0/ && p==\"B\" {sb=NR} "
                 "/finished before the menu/ && p==\"C\" {fm++} /state save slot 2: 0/ && p==\"C\" {c2++} "
                 "END {exit !(n[\"A\"]==1 && a1==1 && fl && sb > fl && ld > sb && n[\"C\"]==1 && c2==1 && fm==1 "
                 "&& !n[\"E\"])}' " D "/held.log");
        CHECK(run(cmd) == 0);
    }
    /* review-fe3 F5: two keys on two slots while held: both written (the first finished before the second is held) */
    CHECK(run("awk '/mark two/ {p=1} p && /finished before a second save/ {f=NR} p && /state save slot 2: 0/ && !a {a=NR} "
              "p && /state save slot 3: 0/ {b=NR} END {exit !(f && a > f && b > a)}' " D "/held.log") == 0);
    CHECK(has("held", "writes while busy 0"));
    CHECK(has("held", CLEAN));

    /* ---- not enough memory for the Core: said in the list, nothing opened (no crash box) ---- */
    CHECK(fe("nomem", "--heap-kb 8000") == 0);
    CHECK(!has("nomem", "script: FAILED"));
    CHECK(has("nomem", "message: Not enough memory for this game"));
    CHECK(!has("nomem", "open " D "/games/delve.nds.tns"));
    CHECK(fe("nomem", "--heap-kb 20000") == 0 || 1);   /* (enough: it opens; the script then fails at "screen message") */
    CHECK(has("nomem", "open " D "/games/delve.nds.tns"));

    /* ---- an adapter in before the driver ---- */
    CHECK(run("head -c 3000 /dev/urandom > " D "/program2.tns") == 0);
    CHECK(fe("off", "--program " D "/program2.tns") == 0);
    CHECK(has("off", "menu: sound 0"));
    CHECK(fe("replug", "--program " D "/program2.tns") == 0);
    CHECK(!has("replug", "script: FAILED"));
    CHECK(has("replug", "fake usb: adapter plugged in, 48000 Hz (not offered: no driver yet)"));
    CHECK(has("replug", "menu: sound 1, device: Unplug the OTG adapter and plug it in again"));
    /* spu3: Sound On in the menu: the core mixes from the game's next frame (no "after a restart"), the reset keeps it;
     * the adapter taken out and put in again: silent and mixing again (the driver no longer has it, devices_sound_ready) */
    CHECK(has("replug", "sound: the core mixes after frame"));
    CHECK(has("replug", "reset: 0") && !has("replug", "(reopening)"));
    CHECK(!has("replug", "SOUND STARTS AFTER A RESTART"));
    CHECK(has("replug", "sound: setup -> streaming (0d8c:0014, 48000 Hz)"));
    /* review-fe2 N5: a computer's cable is not an adapter in before the driver */
    CHECK(fe("cable", "--program " D "/program2.tns") == 0);   /* program2: Sound On now (replug saved it); off again: */
    CHECK(has("cable", "cable plugged in"));
    CHECK(has("cable", "menu: sound"));
    CHECK(!has("cable", "Unplug the adapter"));
    usb_line("replug", -1, &raw, &under);
    spu3_cases();
    CHECK(raw > 100000 && raw != ~0u);
    CHECK(has("replug", CLEAN));
}
