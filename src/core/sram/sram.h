/* M7: the program's hottest 4 KB pages run from the CX II's on-chip SRAM, remapped by gpSP r19's mover (sram.c; DEVNOTES
 * "M7 on-chip SRAM", FINDINGS Part 28). Every page keeps its address: nothing else in the program changes.
 * Off unless nds_sram is set; with it off nothing here writes the SRAM (sram_boot only reads the record words). Plain C. */
#ifndef NDS4_SRAM_H
#define NDS4_SRAM_H
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* the switch (headless sram=N; the frontend's ON-CHIP MEMORY tile under its crash-marker protocol, src/app/srammode.c):
 * 0 off (the default), 1 level 1: the 9 pages nothing has written since power-on in two CX II dumps (RESEARCH
 * 2.3) and the table page beside them; 2 level 2: level 1, then (only once level 1's pages mapped and verified in this
 * run) 26 more pages and a second table page in 0xA4008000-0xA4022FFF, the boot loader's bytes (byte for byte the same
 * in both dumps; checked against their CRC-32 before use, saved and put back); 3 TEST: level 1's tables for the same
 * megabytes, every page mapped to itself, nothing moved (what the TLB costs alone); 4 TEST 2 (review-sram1 L2-4):
 * level 2's tables the same way (after level 1's, as level 2); 5 level 3 (EXP-0116): level 2 and up to 13 more pages,
 * those of nds_sram_l3 (on the calculator only the pages the hardware probe passed: SRAM_L3_PROVEN). Read by sram_start and at every
 * nds_core_open (the hot stretch follows it there: mapped once, left until the program quits or the switch changes). */
extern int nds_sram;
extern uint32_t nds_sram_avoid;  /* measurement knob (headless sramavoid=MASK): regions of level 2's dynamic mapping left out */
/* level 3's pages allowed, a bit each in sram.c's order (0xA4023000, 0xA4027000-0xA402A000, 0xA4034000,
 * 0xA4036000-0xA403C000); headless sraml3=MASK. On the calculator SRAM_L3_PROVEN is and-ed to it: the pages that
 * tools/sram_probe's level 3 build passed on a CX II. 0 until then: the switch at 5 is then level 2, and the write trap
 * refuses these pages. */
#define SRAM_PAGES3    13
/* EXP-0116: level 3 is in this program (Makefile SRAM_L3, the probe, the unit suite). 0: all of it folds away but the undo of
 * a record another build left, so a build without it keeps the size, and with that the addresses, it had before (its 5 KB of
 * cold code moved everything after it by a page: 0.1 ms a frame slower on Platinum in the model) */
#ifndef NDS_SRAM_LEVEL3
#define NDS_SRAM_LEVEL3 0
#endif
#define SRAM_L3_ALL    0x1FFFu
#ifndef SRAM_L3_PROVEN
#define SRAM_L3_PROVEN 0u
#endif
extern uint32_t nds_sram_l3;
extern uint32_t nds_sram_plan;   /* measurement knob (headless sramplan=MASK): 1 the ARM9 arena's pages, 2 the hot stretch */

/* what may go to the SRAM, in order (the mover takes pages from the first region on while pages and tables last):
 * [va, va + len) rounded to whole 4 KB pages (out for code, in for a dynamic region), at most max_pages of them from
 * its start; dynamic: written while it runs (the JIT's arena): its pages go back to normal memory with what was
 * written into them */
typedef struct sram_region { uint32_t va, len, max_pages, dynamic; } sram_region_t;
#define SRAM_PAGES1    9            /* level 1: 7 for the hot stretch, 2 for the ARM9 arena */
#define SRAM_PAGES2    26           /* level 2: 9 more for the hot stretch, 17 for the dynamic mapping */
#define SRAM_PAGES     (SRAM_PAGES1 + SRAM_PAGES2)
#define SRAM_L3_STRETCH 12          /* level 3: so many more pages for the hot stretch's mapping, the rest for the dynamic one */
#define SRAM_MAP_PAGES 32           /* at most in one mapping (its record) */
#define SRAM_SECTIONS  5            /* at most megabytes with a second-level table in one mapping (1 KB each) */

/* At program start, before anything else of the core, once: a mapping a run left behind (the program died, the OS
 * lived) is undone and its pages copied back: ours ("NDS2", both records; "NDS1" of a level-1 build) and gpSP r19's
 * ("GPS2", and its older "GPS1"),
 * as gpSP's own start does (gpSP's first: review-sram1 S2-2). Reads the record words; writes only when a record's
 * entries are live, with the tile Off too. Returns bits: 1 ours undone (a run of ours did not end), 2 gpSP's undone,
 * 4 one left on (it covers this program's own code, or an entry's descriptor is not its megabyte's section: S2-5;
 * sram_state says "reset the calculator", and this program's starts are refused). */
int sram_boot(void);
/* The hot stretch to the SRAM, once per program start (gpSP's sram_enable at start); 0 = on. The core calls it too at
 * the first nds_core_open with the switch on if the frontend did not. */
int sram_start(void);
/* At quit, with the files still open to us (gpSP's nspire_sram_stop): every mapping off, the arena's pages copied back,
 * the static pages compared with their SRAM copy, every SRAM byte put back, the marker removed when nothing changed.
 * Safe to call twice. */
void sram_quit(void);
/* The abort path and exit() (gpSP's at_exit): the mappings and the SRAM's bytes back, no file calls, the marker left. */
void sram_abort(void);
int sram_active(void);                 /* a mapping is on */
uint32_t sram_pages_on(void);          /* pages moved now (TEST: 0) */
uint32_t sram_pages_arena(void);       /* of them, the dynamic mapping's (the open game's arena, level 2's context and Core) */
/* 1 once a stop found an SRAM code page changed by someone else (review-sram1 finding 1): no mapping for the rest of
 * the run, the marker stays (the next start turns the setting off) */
int sram_was_changed(void);
/* one line: "sram: hot stretch ...; arena ..." */
const char *sram_state(void);
/* the frontend's crash marker: fn(1) writes and closes it (returns 1 when it is on flash), fn(0) removes it. On the
 * calculator no marker means no SRAM (refused before any write). */
void sram_set_marker(int (*fn)(int on));

/* the core's use (noods_core.cpp): at nds_core_open after the allocations (the hot stretch as the switch says, then
 * the ARM9 arena's first pages), at nds_core_close before the arena is freed */
int sram_core_on(void *jit_ctx);
void sram_core_off(void);
int sram_arena_on(void);
/* the dynamic mapping is level 1's (only the ARM9 arena's pages): nds_core_reset keeps the arena and so the mapping;
 * at level 2 it also holds pages of the Core and of the interpreter's context, which a reset frees: taken down first */
int sram_arena_keep(void);
int sram_wants_level2(void);           /* the switch asks for level 2 (On 2, Test 2): the JIT's zones are level 2's */
extern const uint32_t sram_zone_pages_l2[2];   /* the ARM9 / ARM7 zones' pages at level 2 (jit.c jit_zone_pages) */
/* review-sram1 L2-1: 1 when [p, p + n) touches a moved page (an OS call's buffer must not); the non-calculator builds
 * check every fwrite and fread with it and abort (sram_io_abort 0: tests count in sram_io_bad) */
int sram_io_check(const void *p, size_t n, const char *what);
extern int sram_io_abort;
extern uint32_t sram_io_bad;
int sram_level(void);                  /* the hot stretch's mapping: 0 off, 1, 2, 3 */
/* M4 JIT stage 6 (review-jit6-hw finding 1): 1 = the 4 KB page holding va is one the arena's mapping moved to the SRAM
 * now (0 in TEST, where nothing moves); the JIT counts for its hot zone only on an arena whose zone page is moved */
int sram_arena_page_on(uint32_t va);
/* review-sram1 N4: changes at every mapping made, refused or taken down (map_on, map_off): the JIT asks
 * sram_arena_page_on again at its next driver entry (jit.c jit_heat_can) */
extern uint32_t sram_map_gen;
/* level 2's one-page regions (interp_glue.cpp sram_regions2): the 4 KB page that holds the most of [lo, lo + len), the
 * first on a tie (a CPU state of 704 bytes may cross a page as the heap places it) */
uint32_t sram_region_page(uint32_t lo, uint32_t len);
/* review-sram1 (fourth pass): what the mover will malloc at the next game's open for the switch as it is now (the frontend's
 * "enough memory?" figure, src/app/heapneed.c): the dynamic mapping's copy of the SRAM pages it takes (level 1 2 pages,
 * level 2 19, level 3 up to 20) and level 2's second table page, and when the hot stretch is (re)made at that open (the
 * switch changed since the program's start, or it was never made) its copy and the table page's; 0 with the switch off or
 * on a 64-bit build */
uint32_t sram_open_heap_bytes(void);
/* the generic mover (the probe, the tests): regions[] onto the hot stretch's mapping (its pages and table slots), and
 * every mapping off */
int sram_enable(const sram_region_t *regions, int n);
/* level 3 has pages to use (on the calculator: the build was made with the mask the hardware probe gave, SRAM_L3): the
 * frontend's "On 2" is then the switch's 5 */
int sram_has_level3(void);
void sram_stop(void);

/* level 2's pages of the dynamic mapping beyond the arenas' (src/core/cpu/interp_glue.cpp: the interpreter's context
 * and the Core's hottest lines, page-aligned inside their objects); max regions; returns how many */
int blk_sram_regions2(void *jit_ctx, sram_region_t *out, int max);
/* level 3's beyond level 2's (src/noods/noods_core.cpp): more pages of the open machine */
int noods_sram_regions3(sram_region_t *out, int max);
/* the hot stretch the linker puts first in .text (src/core/sram/hot_sections.ld): nds_hot_begin ... nds_hot_end */
void nds_hot_begin(void);
void nds_hot_end(void);
/* EXP-0116, level 3: the code and the hot static data after the stretch (hot_sections.ld): code up to nds_l3_data, data
 * from there to nds_l3_end (written while mapped); absent from a link without the ordering file */
extern char nds_l3_data[] __attribute__((weak)), nds_l3_pf[] __attribute__((weak)), nds_l3_end[] __attribute__((weak));
extern int r3df_pf_onchip __attribute__((weak));   /* (r3df_raster.c: set when its array's first whole page is mapped) */
/* the qemu builds' stand-in for the page-table switch: the ARM926 plugin's fastmark= hook (tools/calc_speed/arm926.c)
 * marks [va, va + len) as SRAM (on = 1) or normal memory again (on = 0) */
void sram_model_mark(uint32_t va, uint32_t len, uint32_t on);
/* tests (tests/suites/sram_map): the simulated MMU of the non-calculator builds */
uint32_t *sram_sim_ttb(void);           /* the fake first-level table (4096 entries; 0 = not made yet) */
uint8_t *sram_sim_sram(void);           /* the fake SRAM, 256 KB for 0xA4000000-0xA403FFFF (0 = not made yet) */
uint32_t sram_sim_lookup(uint32_t va);  /* the physical address the fake tables give va, ~0 if none */
void sram_sim_reset(void);              /* fake table and SRAM as the calculator's at power-on (SRAM: a pattern) */
uint32_t sram_test_undo_page(void);     /* the page of the mover's undo code (finding 10's refusal) */
int sram_test_guard(uint32_t pa, uint32_t len);   /* the trap on the mover's SRAM writes: 1 = allowed */
/* tests: what the hot stretch's mapping takes for a link with these symbols (0 data, 0 stop: no level 3 block): 1 to 3 regions */
int sram_test_stretch(uint32_t begin, uint32_t end, uint32_t data, uint32_t stop, int level, sram_region_t *rg);
uint32_t sram_test_page(int n);         /* the n-th SRAM page of the list (level 1's 9, level 2's 26, level 3's 13) */
uint32_t sram_test_crc(const void *page);   /* level 2's check: zlib's CRC-32 of a 4 KB page */
void sram_test_reset_run(void);         /* tests: as a new program run (the taint of finding 1 and a refused start cleared) */
extern uint32_t sram_test_flags;        /* tests: 1 = the verification fails (the undo path), 2 = the checksum at stop finds
                                         * a static page changed, 4 = the switch reads as not taken (simulated MMU) */
extern uint32_t sram_test_stale_mb;     /* tests: the switch reads as not taken in this megabyte only (S2-4) */

#ifdef __cplusplus
}
#endif
#endif
