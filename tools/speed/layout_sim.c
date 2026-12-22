/* perf/layout: the ARM926 plugin's instruction cache replayed at another code layout.
 *   layout_sim TRACE RELOC FASTLO FASTHI TEXTLO TEXTHI [FILL FASTFILL]
 * TRACE: the plugin's itrace= output (tools/calc_speed/arm926.c): uint32 pairs (first pc | fast bit, last pc) of every
 * run of fetches inside one 32-byte line, frame marks, TLB events (arm926.c's itrace= text has the format). RELOC: lines "OLD_START OLD_END
 * NEW_START" (hex): where each input section of the traced ELF lies in the layout being priced (tools/speed/
 * layout_eval.py makes it from two link maps); an address inside [TEXTLO, TEXTHI) (the traced ELF's static code) that
 * RELOC does not list keeps its address; FASTLO..FASTHI (hex, new addresses) is the hot stretch of the new layout:
 * its fills cost FASTFILL, other static fills FILL. Addresses outside [TEXTLO, TEXTHI) (the JIT's arenas, the stubs'
 * copies) keep their address and the fast bit the trace recorded (the mover's pages). The cache is the plugin's: 16 KB,
 * 4 ways, 32-byte lines, round-robin victim per set, looked up only when the fetch changes line.
 * The TLB is the plugin's too (tlb=1 traces: its data-side lookups and the megabytes' geometry are in the trace), at
 * tools/calib/measured_timings.txt's costs (section 10, page 110, page with its table in SRAM 24 cycles; EXP-0101: the
 * fetches look in 8 entries first, and a miss there that the main TLB has costs 10, a page's 12). The instruction cache
 * is replaced round-robin here, at random in those timings: compare two layouts, not the replay with the plugin.
 * Prints per frame "frame K slow N fast M tlbi A tlbd B tlbcyc C plugin P fast Q tlbi R tlbd S" (P..S: the plugin's
 * own counts in that frame at the traced layout, for the replay's check) and a total line "total frames F slow N fast M
 * tlbi A tlbd B cycles C" (C = N * FILL + M * FASTFILL + the TLB's walks; the plugin's waits for the write buffer and
 * the LCD come on top). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SETS 128
#define WAYS 4
static uint64_t tag[SETS * WAYS];
static uint8_t victim[SETS];
static uint32_t *ro, *re, *rn;	/* relocation: old start, old end, new start (sorted by old start) */
static int rlen;

static int cmp3(const void *a, const void *b)
{
    const uint32_t *x = a, *y = b;
    return x[0] < y[0] ? -1 : x[0] > y[0];
}

static uint32_t reloc(uint32_t pc, int *found)
{
    static int last = -1;
    if (last >= 0 && pc >= ro[last] && pc < re[last])
    {
	*found = 1;
	return rn[last] + (pc - ro[last]);
    }
    int lo = 0, hi = rlen - 1;
    while (lo <= hi)
    {
	int mid = (lo + hi) / 2;
	if (pc < ro[mid])
	    hi = mid - 1;
	else if (pc >= re[mid])
	    lo = mid + 1;
	else
	{
	    last = mid;
	    *found = 1;
	    return rn[mid] + (pc - ro[mid]);
	}
    }
    *found = 0;
    return pc;
}

/* the plugin's TLB (tools/calc_speed/arm926.c tlb_geom, tlb_access): 64 entries, 32 sets x 2 ways, round-robin per
 * set, unified; a megabyte is one section unless the trace's geometry splits it into 64 KB pages and, in the chunks of
 * its mask, 4 KB pages; the instruction side looks it up only on a miss of its own 8 entries, replaced in turn (utlb=8;
 * the data side's ran in the plugin: the trace holds only its main-TLB lookups) */
static struct { uint8_t split, in_sram; uint16_t small_mask; } tlb_mb[4096];
static struct { uint32_t base, mask; uint8_t valid; } tlb_main[32][2];
static uint8_t tlb_victim[32];
#define UTLB 8
static struct { uint32_t base, mask; } utlb[UTLB];	/* (mask 0: empty) */
static int utlb_next, utlb_last, tlb_missed;	/* tlb_missed: the last tlb_lookup walked */
static uint64_t tlb_sec = 10, tlb_page = 110, tlb_spage = 24, utlb_sec = 10, utlb_page = 12;

static int utlb_has(uint32_t va)
{
    if (utlb[utlb_last].mask && (va & utlb[utlb_last].mask) == utlb[utlb_last].base)
	return 1;
    for (int k = 0; k < UTLB; k++)
	if (utlb[k].mask && (va & utlb[k].mask) == utlb[k].base)
	{
	    utlb_last = k;
	    return 1;
	}
    return 0;
}

static uint64_t tlb_lookup(uint32_t va, int is_data)
{
    uint32_t mb = va >> 20, mask;
    int shift;
    uint64_t cost;
    if (!tlb_mb[mb].split)
	mask = 0xFFF00000u, shift = 20, cost = tlb_sec;
    else
    {
	if ((tlb_mb[mb].small_mask >> ((va >> 16) & 15u)) & 1u)
	    mask = 0xFFFFF000u, shift = 12;
	else
	    mask = 0xFFFF0000u, shift = 16;
	cost = tlb_mb[mb].in_sram ? tlb_spage : tlb_page;
    }
    uint32_t base = va & mask;
    if (!is_data)
    {
	utlb[utlb_next].base = base, utlb[utlb_next].mask = mask;
	utlb_last = utlb_next;
	utlb_next = (utlb_next + 1) % UTLB;
    }
    tlb_missed = 0;
    int set = (int) ((va >> shift) & 31u);
    for (int w = 0; w < 2; w++)
	if (tlb_main[set][w].valid && tlb_main[set][w].mask == mask && tlb_main[set][w].base == base)
	    return shift == 20 ? utlb_sec : utlb_page;
    int v = tlb_victim[set];
    tlb_victim[set] = (uint8_t) (v ^ 1);
    tlb_main[set][v].base = base, tlb_main[set][v].mask = mask, tlb_main[set][v].valid = 1;
    tlb_missed = 1;
    return cost;
}

int main(int argc, char **argv)
{
    if (argc < 7)
    {
	fprintf(stderr, "usage: layout_sim TRACE RELOC FASTLO FASTHI TEXTLO TEXTHI [FILL FASTFILL]\n");
	return 2;
    }
    FILE *t = fopen(argv[1], "rb"), *r = fopen(argv[2], "r");
    if (!t || !r)
    {
	fprintf(stderr, "layout_sim: can't read %s\n", t ? argv[2] : argv[1]);
	return 1;
    }
    uint32_t fastlo = strtoul(argv[3], 0, 16), fasthi = strtoul(argv[4], 0, 16);
    uint32_t textlo = strtoul(argv[5], 0, 16), texthi = strtoul(argv[6], 0, 16);
    uint64_t fill = argc > 7 ? strtoull(argv[7], 0, 0) : 110, fastfill = argc > 8 ? strtoull(argv[8], 0, 0) : 23;
    int cap = 4096;
    uint32_t *tmp = malloc(cap * 12);
    unsigned a, b, c;
    while (fscanf(r, "%x %x %x", &a, &b, &c) == 3)
    {
	if (rlen == cap)
	    tmp = realloc(tmp, (cap *= 2) * 12);
	tmp[rlen * 3] = a, tmp[rlen * 3 + 1] = b, tmp[rlen * 3 + 2] = c;
	rlen++;
    }
    fclose(r);
    qsort(tmp, rlen, 12, cmp3);
    ro = malloc(rlen * 4), re = malloc(rlen * 4), rn = malloc(rlen * 4);
    for (int i = 0; i < rlen; i++)
	ro[i] = tmp[i * 3], re[i] = tmp[i * 3 + 1], rn[i] = tmp[i * 3 + 2];
    for (int i = 0; i < SETS * WAYS; i++)
	tag[i] = ~(uint64_t) 0;
    static uint32_t buf[1 << 16];
    size_t n;
    uint64_t last_line = ~(uint64_t) 0, slow = 0, fast = 0, frames = 0, tlbi = 0, tlbd = 0, tlbc = 0;
    uint64_t fslow = 0, ffast = 0, ftlbi = 0, ftlbd = 0, ftlbc = 0;
    int64_t frame = -1, next_frame = -1;
    int stats_next = 0;
    uint32_t pm = 0, pf = 0, pti = 0, ptd = 0, cm = 0, cf = 0;
    while ((n = fread(buf, 4, sizeof buf / 4, t)) > 0)
    {
	if (n & 1)
	{
	    fprintf(stderr, "layout_sim: odd trace length\n");
	    return 1;
	}
	for (size_t i = 0; i + 1 < n; i += 2)
	{
	    uint32_t p = buf[i], q = buf[i + 1];
	    if (stats_next == 2)
	    {
		cm = p, cf = q, stats_next = 1;	/* the plugin's instruction misses so far (all, fast) */
		continue;
	    }
	    if (stats_next == 1)
	    {
		/* and its TLB misses so far: the frame just ended */
		if (frame >= 0)
		    printf("frame %lld slow %llu fast %llu tlbi %llu tlbd %llu tlbcyc %llu plugin %u fast %u tlbi %u tlbd %u\n",
			   (long long) frame, (unsigned long long) fslow, (unsigned long long) ffast,
			   (unsigned long long) ftlbi, (unsigned long long) ftlbd, (unsigned long long) ftlbc, cm - pm, cf - pf,
			   p - pti, q - ptd);
		pm = cm, pf = cf, pti = p, ptd = q, stats_next = 0;
		frame = next_frame, fslow = ffast = ftlbi = ftlbd = ftlbc = 0;
		continue;
	    }
	    if (p == 0xFFFFFFFFu)
	    {
		stats_next = 2, next_frame = q == 0xFFFFFFFFu ? -1 : (int64_t) q;
		if (q != 0xFFFFFFFFu)
		    frames++;
		continue;
	    }
	    if (p == 0xFFFFFFFDu)
	    {
		uint32_t mb = q >> 20;
		tlb_mb[mb].split = (q >> 17) & 1, tlb_mb[mb].in_sram = (q >> 16) & 1, tlb_mb[mb].small_mask = q & 0xFFFF;
		memset(tlb_main, 0, sizeof tlb_main);
		memset(tlb_victim, 0, sizeof tlb_victim);
		memset(utlb, 0, sizeof utlb);
		continue;
	    }
	    if (p == 0xFFFFFFFEu)
	    {
		uint32_t va = q;
		int found;
		if (va >= textlo && va < texthi)
		    va = reloc(va, &found);
		uint64_t c = tlb_lookup(va, 1);
		tlbc += c, ftlbc += c;
		if (tlb_missed)
		    tlbd++, ftlbd++;
		continue;
	    }
	    int isfast = p & 1, found = 0;
	    p &= ~1u;
	    uint32_t np = p, nq = q;
	    if (p >= textlo && p < texthi)
	    {
		np = reloc(p, &found);
		nq = np + (q - p);
		isfast = np >= fastlo && np < fasthi;
	    }
	    if (!utlb_has(np))
	    {
		uint64_t c = tlb_lookup(np, 0);
		tlbc += c, ftlbc += c;
		if (tlb_missed)
		    tlbi++, ftlbi++;
	    }
	    for (uint64_t l = np >> 5; l <= (nq >> 5); l++)
	    {
		if (l == last_line)
		    continue;
		last_line = l;
		int set = (int) (l & (SETS - 1));
		uint64_t *tg = &tag[set * WAYS];
		if (tg[0] == l || tg[1] == l || tg[2] == l || tg[3] == l)
		    continue;
		int w = victim[set];
		victim[set] = (uint8_t) ((w + 1) % WAYS);
		tg[w] = l;
		if (isfast)
		    fast++, ffast++;
		else
		    slow++, fslow++;
	    }
	}
    }
    printf("total frames %llu slow %llu fast %llu tlbi %llu tlbd %llu cycles %llu\n", (unsigned long long) frames,
	   (unsigned long long) slow, (unsigned long long) fast, (unsigned long long) tlbi, (unsigned long long) tlbd,
	   (unsigned long long) (slow * fill + fast * fastfill + tlbc));
    fclose(t);
    return 0;
}
