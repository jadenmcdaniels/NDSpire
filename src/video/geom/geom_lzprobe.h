// geom-lazy (DEVNOTES "geom-lazy"): counters of the lazy path's delivery (where the fast timing's recorded stretches
// get their words: the CPU's GXFIFO stores, DMA runs, the display-list cache). Built only with LAZYPROBE=1 (make pc
// LAZYPROBE=1: -DGEOM_LZPROBE, under build/lzprobe); every hook is empty in every other build. It observes only.
// The counters are printed at exit (to stderr, or LZP_OUT=FILE): run a scene to its window's first frame and to its
// last, and take the difference.
#pragma once
#include <cstdint>

#ifdef GEOM_LZPROBE
#include <cstdio>
#include <cstdlib>
#define LZP_COUNTERS(X) \
    X(cpuWords) X(cpuWordsSkip) X(cpuWordsIrqMode) X(cpuWordsIe21) \
    X(w32Part) X(w32NotLazy) X(w32Dl) X(w32NotClean) X(w32CmdWord) X(w32Nop) X(w32MultiStart) X(w32K0) X(w32K16) \
    X(w32Run) X(w32RunTook) X(w32Irq) X(w32SkipOne) \
    X(endCalls) X(endFold) X(endRun) X(endSkipRun) \
    X(runCalls) X(runWordsIn) X(runWordsTaken) X(runCmds) X(runCmdsKind) \
    X(runFromW32) X(runFromEnd) X(runFromSkip) X(runWordsSkip) \
    X(gxqOpens) X(gxqCloses) X(gxqFlushes) X(gxqWords) X(gxqHeldAtSave) X(gxqHeldAtLoad) \
    X(dmaRuns) X(dmaWords) X(dlCalls) X(dlWordsIn) X(dlExtend) X(dlOpen) X(dlRefuseLazy) X(dlRefuseOpen) \
    X(dlRefuseClean) X(dlRefuseFull) X(dlRefusePage) X(dlClose) X(dlCloseWords) X(dlHit) X(dlBuilt) X(dlRejected) \
    X(dlSkipPage) X(dlFallbackWords) X(dlWatchClose) X(dmaRunWords) X(dmaRunCalls) X(skipRunCalls) X(skipRunWords) \
    X(replayDl) X(replayDlCull) X(replayDlChunks) X(replayDlChunkCull) X(replayCmds) X(replays) \
    X(gxstatReads) X(settles) X(swaps) X(irqLevel) X(gxIrqCalls) X(materialiseIn) X(lazySwaps)
struct LzProbe {
#define LZP_F(n) uint64_t n;
    LZP_COUNTERS(LZP_F)
#undef LZP_F
    uint64_t cpuCmd[256];  // commands from the CPU's command words (each byte of a word the CPU wrote as a command)
    uint64_t runCmd[256];  // commands lazyRun took from DMA runs (skipRunLazy's caller)
    LzProbe() { static bool reg = false; if (!reg) { reg = true; atexit(dump); } }
    static void dump();
};
extern LzProbe lzp;
inline void LzProbe::dump() {
    const char *o = getenv("LZP_OUT");
    FILE *f = o && *o ? fopen(o, "w") : stderr;
    if (!f) return;
#define LZP_P(n) fprintf(f, "lzp %s %llu\n", #n, (unsigned long long)lzp.n);
    LZP_COUNTERS(LZP_P)
#undef LZP_P
    for (int i = 0; i < 256; i++) if (lzp.cpuCmd[i]) fprintf(f, "lzp cpuCmd %02x %llu\n", i, (unsigned long long)lzp.cpuCmd[i]);
    for (int i = 0; i < 256; i++) if (lzp.runCmd[i]) fprintf(f, "lzp runCmd %02x %llu\n", i, (unsigned long long)lzp.runCmd[i]);
    if (f != stderr) fclose(f);
}
#define LZP(x) x
#else
#define LZP(x) ((void)0)
#endif
