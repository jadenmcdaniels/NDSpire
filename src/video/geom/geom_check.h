/* GEOM=check totals (geom_check.cpp); the geom suite and the replay tool read them. */
#pragma once
#include <cstdint>

struct GeomCheckStats {
    uint64_t calls, commands, swaps, reads, vertices, polygons, diffs, submitted;
    uint32_t maxReports; // differences printed in full (0 = 1)
};
extern GeomCheckStats geomCheckStats;
// dec05-geom: 0 (default): an open skim is ended before every comparison (its recovery runs at every call boundary and
// everything is compared every time); 1 (GEOM_CHECK_SKIMLAG=1): it stays open as in the emulator, and what it has left
// undone is compared when it has ended
extern int geomCheckSkimLag;

// GEOM_DUMP=FROM:N:PATH (check build): after swap FROM, the engine's state (saveState) and every call until swap
// FROM+N, as (kind, a, b) words; tools/geombench replays them. Kinds: 0x100|command = a named FIFO port write
// (a = mask, b = value); the others below (reads: a = index, b = the value the game got).
enum { GREC_GXFIFO = 1, GREC_GXSTAT, GREC_RUN, GREC_SWAP, GREC_RD_GXSTAT, GREC_RD_POS, GREC_RD_VEC,
       GREC_RD_RAMCOUNT, GREC_RD_CLIPMTX, GREC_RD_VECMTX };
#define GEOM_DUMP_MAGIC 0x47454F31u // "GEO1"
