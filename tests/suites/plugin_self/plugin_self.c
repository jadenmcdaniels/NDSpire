/* The ARM926 plugin on programs whose counts are known by construction (tools/calc_speed/plugin_progs.S). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"
#include "plugtest.h"

#define OUT NDSPIRE_BUILD_DIR "/plugin_tests/self.out"

void suite_run(void)
{
    char jlo[32], buf[160];
    int built = pt_build();
    CHECK(built == 0);
    if (built)
        return;

    /* 1000 straight-line ADDs between two marks: 1000 + bx lr + the two bl + the mark's bx lr = 1004 */
    CHECK(pt_run('0', OUT, "") == 0);
    CHECK(pt_value(OUT, "frame_insns", NULL, 0) == 1004);
    CHECK(pt_value(OUT, "cycles", "instructions", 0) > 1004);	/* a taken branch costs more than 1 */

    /* strided loads over 4 KB (fits the cache): 128 misses; over 16 KB twice (round-robin thrash): 1024 */
    CHECK(pt_run('1', OUT, "") == 0);
    CHECK(pt_value(OUT, "cycles", "dmiss", 0) == 128);
    CHECK(pt_run('2', OUT, "") == 0);
    CHECK(pt_value(OUT, "cycles", "dmiss", 0) == 1024);

    /* Both marked frames count. Only wpages=2 drops the read after the last mark. */
    {
	char addr[32], line[32], page[32], args[80];
	int64_t cycles = -1;
	CHECK(pt_sym("coldbuf", addr, sizeof addr) == 0);
	unsigned long base = strtoul(addr, NULL, 16);
	for (int mode = 0; mode <= 2; mode++)
	{
	    snprintf(args, sizeof args, ",dlines=1,pages=1,wpages=%d", mode);
	    CHECK(pt_run(';', OUT, args) == 0);
	    for (int i = 0; i < 3; i++)
	    {
		unsigned long address = base + 4096 * i;
		int expected = mode == 2 && i == 2 ? -1 : 1;
		snprintf(line, sizeof line, "%lx", address);
		snprintf(page, sizeof page, "dpage %lx", address & ~4095ul);
		CHECK(pt_value(OUT ".dlines", line, NULL, 0) == expected);
		CHECK(pt_value(OUT ".pages", page, NULL, 1) == expected);
	    }
	    if (mode == 0)
		cycles = pt_value(OUT, "frames", NULL, 0);
	    CHECK(cycles > 0 && pt_value(OUT, "frames", NULL, 0) == cycles);
	}
    }

    /* write 17 instructions and run them without a maintenance call: 17 stale fetches; after inval none
     * new; rewriting word 0 makes line 0's 8 instructions stale again */
    CHECK(pt_sym("jitbuf", jlo, sizeof jlo) == 0);
    snprintf(buf, sizeof buf, ",jitlo=%s,jithi=%lx", jlo, strtoul(jlo, NULL, 16) + 128);
    {
	char inv[32], ex[256];
	CHECK(pt_sym("inval", inv, sizeof inv) == 0);
	snprintf(ex, sizeof ex, "%s,inval=%s", buf, inv);
	CHECK(pt_run('3', OUT, ex) == 0);
	CHECK(pt_value(OUT, "stale", NULL, 0) == 25);
	CHECK(pt_run('3', OUT, buf) == 0);		/* no inval hook: nothing clears: 3 runs of 17 */
	CHECK(pt_value(OUT, "stale", NULL, 0) == 51);
    }
    CHECK(pt_run('3', OUT, "") == 0);			/* tracking off: counter stays 0 */
    CHECK(pt_value(OUT, "stale", NULL, 0) == 0);

    /* (dec06 dense) wi=: the block of program ':' (7 of its words run between the marks) with its classes left out:
     * the frame's instructions drop by exactly the words of the classes run, and FILE.wi counts them */
    {
	char wr[160], ex[256];
	const char *wo = OUT ".wi";
	int64_t n0, n;
	snprintf(wr, sizeof wr, "%s,inval=", buf);
	CHECK(pt_sym("inval", ex, sizeof ex) == 0);
	snprintf(wr + strlen(wr), sizeof wr - strlen(wr), "%s,wir=%s-%lx", ex, jlo, strtoul(jlo, NULL, 16) + 128);
	snprintf(ex, sizeof ex, "%s,wi=0", wr);
	CHECK(pt_run(':', OUT, ex) == 0);
	n0 = pt_value(OUT, "frame_insns", NULL, 0);
	CHECK(n0 > 7);
	CHECK(pt_value(wo, "range", "head", 0) == 2 && pt_value(wo, "range", "headk", 0) == 2);
	CHECK(pt_value(wo, "range", "sub", 0) == 1 && pt_value(wo, "range", "reg", 0) == 2);
	static const struct { const char *arg; int drop, head, sub, reg; } wc[] = {
	    { "wi=1", 2, 2, 0, 0 }, { "wi=2", 1, 0, 1, 0 }, { "wi=4", 2, 0, 0, 2 }, { "wi=8", 0, 0, 0, 0 },
	    { "wi=7", 5, 2, 1, 2 }, { "wi=4,wiregs=1000", 0, 0, 0, 0 },
	};
	for (unsigned k = 0; k < sizeof wc / sizeof wc[0]; k++) {
	    snprintf(ex, sizeof ex, "%s,%s", wr, wc[k].arg);
	    CHECK(pt_run(':', OUT, ex) == 0);
	    n = pt_value(OUT, "frame_insns", NULL, 0);
	    CHECK(n == n0 - wc[k].drop);
	    CHECK(pt_value(wo, "wi", "head", 0) == wc[k].head && pt_value(wo, "wi", "sub", 0) == wc[k].sub &&
		  pt_value(wo, "wi", "reg", 0) == wc[k].reg);
	}
    }

    /* 100 MCR p15 (not executed: condition false): mcr=N adds exactly 100 * N cycles to the frame */
    {
	int64_t c0, c7;
	CHECK(pt_run('5', OUT, "") == 0);
	c0 = pt_value(OUT, "frames", NULL, 0);
	CHECK(pt_run('5', OUT, ",mcr=7") == 0);
	c7 = pt_value(OUT, "frames", NULL, 0);
	CHECK(c0 > 0 && c7 - c0 == 700);
    }

    /* perf/layout: itrace= writes frame 0's fetches as runs (first, last) inside one line. With pertb=0 (a callback
     * per instruction) every fetch is in a run once, so the runs' instructions add up to the frame's 1004 (the default
     * bulk mode sees only each line's first fetch); the frame starts with (0xFFFFFFFF, 0) and the plugin's counts, the
     * next mark's triple (0xFFFFFFFF, 1) ends it, and no run crosses a 32-byte line; with tlb=1 the same */
    for (int tlb = 0; tlb < 2; tlb++)
    {
	char ex[200];
	snprintf(ex, sizeof ex, ",itrace=%s%s" NDSPIRE_BUILD_DIR "/plugin_tests/self.itrace,itrace_from=0,itrace_n=1,pertb=0%s",
		 NDSPIRE_BUILD_DIR[0] == '/' ? "" : getenv("PWD"), NDSPIRE_BUILD_DIR[0] == '/' ? "" : "/", tlb ? ",tlb=1" : "");
	CHECK(pt_run('0', OUT, ex) == 0);
	FILE *f = fopen(NDSPIRE_BUILD_DIR "/plugin_tests/self.itrace", "rb");
	CHECK(f != NULL);
	if (!f)
	    continue;
	uint32_t w[2];
	long n = 0, marks = 0, cross = 0, stats = 0, insns = 0, frame = -1;
	while (fread(w, 4, 2, f) == 2)
	{
	    n++;
	    if (stats)
	    {
		stats--;
		continue;
	    }
	    if (w[0] == 0xFFFFFFFFu)
	    {
		if (marks++ == 0)
		    frame = w[1];
		stats = 2;
		continue;
	    }
	    if (w[0] >= 0xFFFFFFFCu)
		continue;
	    uint32_t a = w[0] & ~1u;
	    cross += (a >> 5) != (w[1] >> 5) || w[1] < a;
	    if (marks == 1)
		insns += (w[1] - a) / 4 + 1;
	}
	fclose(f);
	CHECK(frame == 0);
	CHECK(marks == 2);
	CHECK(cross == 0);
	CHECK(insns == 1004);
	CHECK(n > 3 + 1004 / 8 - 2);
    }
}
