/* tns_link: the calculator program's link, read from the elf make tns leaves (build/tns/nds4nspire.elf, built
 * by make test's test-build step). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include "check.h"

/* the hot list the calculator link was ordered by: the profiled order when make tns used the committed profile
 * (mk/pgo.mk: it drops what GCC merges under the profile), else hot_sections.ld */
#ifndef TNS_HOT_ORDER
#define TNS_HOT_ORDER "src/core/sram/hot_sections.ld"
#endif
#define ELF NDSPIRE_BUILD_DIR "/tns/nds4nspire.elf"
static int run(const char *cmd) { int r = system(cmd); return r == -1 ? -1 : WEXITSTATUS(r); }

/* the address of a symbol, 0 if absent */
static unsigned long sym(const char *name)
{
    char cmd[256], line[256];
    unsigned long a = 0;
    snprintf(cmd, sizeof cmd, "arm-none-eabi-nm " ELF " | awk '$3 == \"%s\" {print $1}'", name);
    FILE *p = popen(cmd, "r");
    if (p && fgets(line, sizeof line, p)) a = strtoul(line, NULL, 16);
    if (p) pclose(p);
    return a;
}

void suite_run(void)
{
    CHECK(run("test -s " ELF) == 0);
    /* review-fe-hw 1: abort() goes through __wrap_abort (the LCD and the timer back), whose __real_abort is
     * Ndless's abort: every call of abort in the link (libstdc++'s terminate included) is the wrap's */
    unsigned long wrap = sym("__wrap_abort"), real = sym("abort");
    CHECK(wrap != 0);
    CHECK(real != 0);
    char cmd[1024];   /* (review-sram1 N5: the checks below are longer than 512) */
    snprintf(cmd, sizeof cmd, "arm-none-eabi-objdump -d " ELF " | grep -E 'bl?x?\\s+[0-9a-f]+ <abort>' | "
             "grep -v '<__wrap_abort' > build/tests/tns_link_calls.txt; true");
    CHECK(run(cmd) == 0);
    /* the only direct call of the real abort is from __wrap_abort's steps (integ/r7, perf/core-stack: abort_steps, which
     * __wrap_abort runs through cs_leave on the OS's stack) */
    CHECK(run("arm-none-eabi-objdump -d " ELF " | awk '/^[0-9a-f]+ <.*>:$/ {f=$2} /<abort>$/ && $0 ~ /\\tbl?\\t/ "
              "{print f}' | sort -u | grep -Ev '^<(__wrap_abort|abort_steps)>:$' | grep -q . ; test $? -ne 0") == 0);
    CHECK(run("arm-none-eabi-objdump -d " ELF " | awk '/^[0-9a-f]+ <.*>:$/ {f=$2} /<__wrap_abort>$/ && $0 ~ /\\tbl?\\t/ "
              "{print f}' | grep -q .") == 0);
    /* review-jit2-hw finding 2: the JIT's cache maintenance is one out-of-line jit_write_code, so the start-up
     * self-test runs the instructions the compiler and the patches run: the per-line I-cache invalidate (c7, c5, 1)
     * exists in the link only inside <jit_write_code>, and the self-test and the dispatcher call it */
    CHECK(sym("jit_write_code") != 0);
    CHECK(run("test \"$(arm-none-eabi-objdump -d " ELF " | awk '/^[0-9a-f]+ <.*>:$/ {f=$2} /cr7, cr5, \\{1\\}/ {print f}' | "
              "sort | uniq -c | awk '{print $1, $2}')\" = '1 <jit_write_code>:'") == 0);
    CHECK(run("arm-none-eabi-objdump -d " ELF " --disassemble=jit_selftest_mask | grep -q 'bl.*<jit_write_code>'") == 0);
    CHECK(run("arm-none-eabi-objdump -d " ELF " --disassemble=jit_step | grep -q 'bl.*<jit_write_code>'") == 0);
    /* M7 (review-sram1 Q4): the program starts at offset 0 (crt0 first: Ndless's loader enters there), the hot stretch
     * begins on the next 4 KB boundary, and every function hot_sections.ld names is inside [nds_hot_begin, nds_hot_end)
     * (ld skips a name that no longer exists without a word: the stretch would shrink unseen); at most 32 KB */
    CHECK(run("arm-none-eabi-readelf -h " ELF " | grep -q 'Entry point address: *0x0$'") == 0);
    /* hardware review G, F2: the unit-test hooks stay out of the calculator build (interp_glue.cpp's #ifndef
     * _TINSPIRE guards: 120 KB of text and 10 KB of data came back silently if one were lost, or if a new blk_test_*
     * were written outside them) */
    CHECK(run("arm-none-eabi-nm " ELF " | grep -qE ' (blk_test_|jit_test_)| _ZN7BlkGlue12check_tablesEv$'; test $? -ne 0") == 0);
    CHECK(run("arm-none-eabi-nm " ELF " | grep -q '^00000000 T _start$'") == 0);
    unsigned long hb = sym("nds_hot_begin"), he = sym("nds_hot_end");
    CHECK(hb == 0x1000 && he > hb && he - hb <= 0x10000);   /* (M7 level 2: exact 16 pages = 64 KB) */
    /* EXP-0116, a build for the SRAM's level 3 (make tns SRAM_L3=MASK): the block after the stretch: its data starts on the
     * very next 4 KB page (a gap would waste a page, a shared page is left out of the stretch) and lies in the image's
     * first megabyte with the stretch; every table and array it is there for is in it (ld skips a name that no longer
     * exists without a word), the raster's array last; the calculator's mover has the pages of the mask, a build
     * without the block none */
    unsigned long l3b = sym("nds_l3_begin"), l3d = sym("nds_l3_data"), l3p = sym("nds_l3_pf"), l3e = sym("nds_l3_end");
    CHECK(!l3b == !l3d && !l3b == !l3p && !l3b == !l3e);
    if (l3b) {
        static const char *const in[] = { "g2d_strip", "r3d_recip_table", "_ZN5Gpu3D11paramCountsE", "_ZL6logTab", "r3df_k2list",
            "r3df_ml", "r3df_lnR", "rcp32", "geom_arm_data", "nds_jit_memreg", "_ZN8ExactDiv10recipTableE", "r3df_st", "_ZN3Spu8deferMixEj" };
        CHECK(l3b >= he && l3b - he < 0x40 && l3d == ((he + 0xFFF) & ~0xFFFul) && l3e < 0x80000);
        for (unsigned k = 0; k < sizeof in / sizeof in[0]; k++) {
            unsigned long a = sym(in[k]);
            if (!(a >= l3d && a < l3p)) printf("tns_link: not in level 3's block: %s (%08lx)\n", in[k], a);
            CHECK(a >= l3d && a < l3p);
        }
        CHECK(sym("pf") == l3p && (l3p & 31) == 0 && l3e - l3p >= 0x14000);
        CHECK(l3p - l3d <= 0xC000);   /* (13 pages at most: the array's first ones are among them) */
    }
    /* Keep the idle-line range and its checks in the space between crt0 and the first hot page. */
    unsigned long range = sym("_ZN3Gpu14rangeIdleLinesEjjRjPKjj");
    unsigned long check = sym("_ZZN3Gpu14rangeIdleLinesEjjRjPKjjENKUljE_clEj");
    unsigned long noop = sym("_ZNK13Gpu3DRenderer11canFastNoopEi");
    CHECK(range && range < noop && noop < hb && (!check || (range < check && check < noop)));
    char hot_order[256] = TNS_HOT_ORDER, buf[256];
    FILE *hf = fopen(NDSPIRE_BUILD_DIR "/tns/hot_order.txt", "r");
    if (hf) {
        if (fgets(buf, sizeof buf, hf)) {
            buf[strcspn(buf, "\r\n")] = '\0';
            FILE *tf = fopen(buf, "r");
            if (tf) { fclose(tf); strcpy(hot_order, buf); }
        }
        fclose(hf);
    }
    snprintf(cmd, sizeof cmd, "sed -n 's/^  \\*(\\.text\\.\\([A-Za-z0-9_.$]*\\))$/\\1/p' '%s' "
             "> build/tests/tns_link_hot.txt && test -s build/tests/tns_link_hot.txt", hot_order);
    CHECK(run(cmd) == 0);
    /* (nm's 8-digit lower-case addresses compare as strings: mawk has no strtonum) */
    snprintf(cmd, sizeof cmd, "arm-none-eabi-nm " ELF " | awk -v lo=%08lx -v hi=%08lx 'NR == FNR {want[$1] = 1; n++; next} "
             "($3 in want) && $2 ~ /[tTwW]/ && \"\" $1 >= lo && \"\" $1 < hi {seen[$3] = 1} "
             "END {k = 0; for (w in want) if (w in seen) k++; exit !(n > 50 && k == n)}' build/tests/tns_link_hot.txt -", hb, he);
    CHECK(run(cmd) == 0);
    /* review-sram1 N5: what the names above cannot see. (1) The register thunks (interp_glue.cpp's jit_tk_* functions,
     * taken by one pattern line): every one the object file has lies inside
     * the stretch (at least 50 of them; EXP-0116, with level 3's block: in the stretch or in the block). (2) A compiler clone (.part.N, .isra.N, .constprop.N) of a listed function,
     * where GCC may move the hot body after a merge: inside the stretch too (sram_hot.py lists a chosen function's
     * clones with it); a .cold part may stay out. Either failing: tools/speed/sram_rank.sh again (TESTING 5). */
    unsigned long l3c = sym("nds_l3_cold"), l3ce = sym("nds_l3_cold_end");
    snprintf(cmd, sizeof cmd, "f=" NDSPIRE_BUILD_DIR "/tns/obj-block/src/core/cpu/interp_glue.o; [ -s $f ] || f=" NDSPIRE_BUILD_DIR "/tns/obj/src/core/cpu/interp_glue.o; "
             "arm-none-eabi-objdump -t $f | awk '$3 == \"F\" && $4 ~ /^[.]text[.].*jit_tk_/ {print $NF}' > build/tests/tns_link_io.txt && "
             "arm-none-eabi-nm " ELF " | awk -v lo=%08lx -v hi=%08lx -v clo=%08lx -v chi=%08lx 'NR == FNR {want[$1] = 1; n++; next} "
             "($3 in want) && $2 ~ /[tT]/ && ((\"\" $1 >= lo && \"\" $1 < hi) || (clo != \"00000000\" && \"\" $1 >= clo && \"\" $1 < chi)) {seen[$3] = 1} "
             "END {k = 0; for (w in want) if (w in seen) k++; exit !(n >= 50 && k == n)}' build/tests/tns_link_io.txt -",
             hb, he, l3c, l3ce);
    CHECK(run(cmd) == 0);
    snprintf(cmd, sizeof cmd, "arm-none-eabi-nm " ELF " | awk -v lo=%08lx -v hi=%08lx 'NR == FNR {w = $1; "
             "while (match(w, /\\.(part|isra|constprop)\\.[0-9]+$/)) w = substr(w, 1, RSTART - 1); base[w] = 1; next} "
             "$2 ~ /[tTwW]/ {s = $3; b = s; c = 0; while (match(b, /\\.(part|isra|constprop)\\.[0-9]+$/)) { b = substr(b, 1, RSTART - 1); c = 1 } "
             "if (c && (b in base) && !(\"\" $1 >= lo && \"\" $1 < hi)) { print \"tns_link: clone outside the stretch:\", s; bad = 1 }} "
             "END {exit bad}' build/tests/tns_link_hot.txt -", hb, he);
    CHECK(run(cmd) == 0);
    /* perf/layout: no code GCC took for cold lies in the stretch: no function of an object's .text.unlikely sections
     * (a function marked cold, or one a profile found cold, gets .text.unlikely.NAME, which no *(.text.NAME) line of
     * hot_sections.ld takes) and no .cold part */
    snprintf(cmd, sizeof cmd, "d=" NDSPIRE_BUILD_DIR "/tns/obj-block; [ -d $d ] || d=" NDSPIRE_BUILD_DIR "/tns/obj; find $d -name '*.o' | "
             "xargs arm-none-eabi-objdump -t 2>/dev/null | awk '$3 == \"F\" && $4 ~ /^\\.text\\.unlikely/ {print $NF}' | "
             "sort -u > build/tests/tns_link_cold.txt && arm-none-eabi-nm " ELF " | awk -v lo=%08lx -v hi=%08lx "
             "'NR == FNR {c[$1] = 1; next} $2 ~ /[tTwW]/ && (($3 in c) || $3 ~ /\\.cold(\\.[0-9]+)?$/) && \"\" $1 >= lo && "
             "\"\" $1 < hi {print \"tns_link: cold code in the stretch:\", $3; bad = 1} END {exit bad}' "
             "build/tests/tns_link_cold.txt -", hb, he);
    CHECK(run(cmd) == 0);
    /* Check the warm groups in the calculator ELF. A missing input section also fails. */
    unsigned long replay = sym("_ZN5Gpu3D6replayEii");
    unsigned long ref = sym("_ZN5Gpu3D11replayDlRefEjiPKhS1_PKj");
    unsigned long mask = sym("r3df_mask_w4_arm");
    /* The stream helper fits before the aligned replay, leaving replay alone in its page. */
    unsigned long stream = sym("_ZN5Gpu3D10skimStreamEPKhRPKjjj");
    unsigned long raster = sym("r3df_p2b_gour_arm");
    CHECK(stream > he && stream < replay);
    CHECK(replay > he && (replay & 0xFFF) == 0);
    CHECK(raster == replay + 0x1000);
    CHECK(ref > replay && (ref & 0x3FF) == 0);
    CHECK(mask > ref && (mask & 0xFFF) == 0);
    /* Duplicating the chunk loop in replayDlRef pushes this group across another page. */
    CHECK(mask - ref <= 0x3400);
    /* perf/layout: the cold block (and the data after it) starts at the same offset in its 4 KB page whatever the code
     * before it weighs (src/core/sram/cold_tail_tns.ld): 0x26c */
    CHECK((sym("nds_cold_begin") & 0xFFF) == 0x26c);
    /* F2 item 5: no float or double in the sound path (no FPU): the frontend's volume and resampler, the device glue,
     * the driver (its OS backend and its sample writer) */
    static const char *const objs[] = { "src/app/audio.o", "src/app/dev/usbsound.o", "src/app/dev/devices.o",
        "src/app/dev/nspire_audio_os.o", "third_party/nspire-usbaudio/src/pcm.o" };
    for (unsigned i = 0; i < sizeof objs / sizeof *objs; i++) {
        char c[400];
        /* objects per CPU variant (mk/tns.mk TNS_OBJ): obj-block for CPU=block (the default), obj for CPU=noods */
        snprintf(c, sizeof c, "f=" NDSPIRE_BUILD_DIR "/tns/obj-block/%s; [ -s $f ] || f=" NDSPIRE_BUILD_DIR "/tns/obj/%s; test -s $f && "
                 "! arm-none-eabi-nm -u $f | grep -q '__aeabi_[fd]\\|__aeabi_[ifl]2[fd]\\|__aeabi_[fd]2'", objs[i], objs[i]);
        CHECK(run(c) == 0);
    }
}
