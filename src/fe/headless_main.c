/* Headless runner: runs a ROM for N frames through fe_api.h with scripted input, prints frame hashes and
 * writes PPM dumps. Same source for the PC and arm-qemu builds.
 *
 *   headless ROM FRAMES [key=value ...]
 *     args=FILE         more arguments from FILE (white space between them; may hold args= and keys=). Needed
 *                       because newlib under qemu-arm keeps at most 255 bytes of command line
 *     keys=SPEC         comma-separated FROM-TO:KEY[+KEY...][@P/L]: keys held for frames FROM..TO inclusive;
 *                       KEY is a b x y l r start select up down left right, or touch/X/Y; @P/L presses for L
 *                       frames every P frames from FROM to TO. keys= may repeat
 *     dump=N[+N...]     frames to write as PREFIX_fNNNN.ppm (256x384, top screen first) and print the hashes of
 *     out=PREFIX        file prefix (default: headless)
 *     quiet=1           no per-dump hash lines (the final line is always printed)
 *     hash=all          print "frame N top=H bottom=H" for every frame
 *     hash=565          the same, with H over the screen's RGB565 picture whichever way the core hands it over (fb
 *                       converted with the frontend's formula, rgb565, or the strips): equal with and without out565
 *     out565=1          draw5 (nds_out565; FE_API 8's NDS_OPT_RGB565): the shown screens leave the core as RGB565.
 *                       Without hash=565 a screen that comes as RGB565 is hashed over those words (not a golden hash)
 *     strips=1          with out565=1: take the lines through the strip sink (nds_core_set_strips) and turn each
 *                       strip into a 240 x 320 portrait buffer as the calculator's frontend does (the cost of getting
 *                       the picture to the LCD is then in the timed frames)
 *     d3again=0         dec05 twod: no 3D line decided again from the last frame's 2D (DEVNOTES "A 3D line again")
 *     g2dfast=0|1       dec09-2dcache: batched 16-bit RGB565 tile-strip 2D renderer (default 1; 0 for A/B)
 *     turn8=0|1         raster-census: pure 3D 4-line strips of the 3D layer turned 8 lines at a time, one 4-word
 *                       write-buffer entry per LCD line (g2d_turn8, src/video/g2d.h; default 1 since integ/r6; 0 = the
 *                       2-line turn, the referee)
 *     turn=1            dec05 twod, with out565=1: every shown screen's picture written by the core straight into a 240 x
 *                       320 portrait buffer of its own at the 1:1 layout's place (32, 24) (devices.h nds_core_set_turn);
 *                       hash=565 and dumps take the picture back from that buffer (nds_core_turned: turned, or the
 *                       last one again): equal with and without turn=1. With lcd=device the model's frontend
 *                       (app.c) decides the turn as the calculator does, on unless turn=0 (app_opt_turn: the A/B)
 *     present=1         the cost model of the frontend's usual path for a drawn frame: fb -> RGB565 (or the rgb565
 *                       copy), the 1:1 blit into a 320 x 240 buffer, its turn into the portrait buffer
 *     measure=N         call the timing mark (WI-3's plugin hook) from frame N on
 *     savestate=N:FILE  after frame N write a state (may repeat)
 *     stateold=1        savestate= writes the layout of the builds before state version 13 (tests)
 *     loadstate=FILE    start from a state: the run goes on at the saved frame + 1, frame numbers absolute
 *     rom=stream cache=SIZE[K|M]   read the ROM through rom_read() with a page cache (WI-5; recorded in options)
 *     rom=ram           the ROM copied to memory (the default; after an earlier rom=stream, off again)
 *     audio=1           set NDS_OPT_AUDIO and drain the sound ring at every fe_vblank (FE_API 2)
 *     wav=FILE          implies audio=1: write everything drained as a 32728 Hz stereo 16-bit WAV (header fixed at exit)
 *     cpu=noods|block   CPU=block builds: NooDS's interpreter or the M3a block interpreter (default block)
 *     cpustats=FILE     CPU=block builds: write the block interpreter's counters at exit (STATS=1 PC build: the
 *                       M3 report's instruction mix, registers, blocks, memory regions; tools/cpu/m3_report.py)
 *     lockstep=1        CPU=block PC builds: run NooDS's interpreter on a shadow core and compare after every guest
 *                       instruction (registers, CPSR, cycles, stores); the run stops at the first divergence
 *     slices=1 [quantum=N] [cacheblocks=N]   CPU=block builds (M3c-2): block slices of N ARM9 cycles (default 512)
 *                       instead of NooDS's per-instruction interleave (timing differs from NooDS); a block cache of
 *                       at most N blocks per CPU
 *     sram=N            M7: the hot stretch and the JIT arenas' first pages remapped onto the on-chip SRAM (0 off, the
 *                       default; 1 level 1: 9 pages; 2 level 2: 35 pages; 3 TEST: level 1's tables only, nothing moved; 4 TEST 2: level 2's; 5 level 3: level 2 and
 *                       up to 13 pages more, sraml3=MASK of them). Off the calculator the mover runs on a simulated MMU and the
 *                       qemu build tells the ARM926 plugin (fastmark=); frames, PCM and states are unchanged.
 *                       sramplan=MASK: what it may take (1 the ARM9 arena's 2 pages, 2 the hot stretch; default 3)
 *                       sramdata=MASK: level 2's data regions (interp_glue.cpp nds_sram_data: 1 ARM9 state, 2 3D engine,
 *                       4 scheduler (integ/r7: events to the timers, the page Spu's first lines share), 8 ARM7 state,
 *                       16 divider+DMA, 32 the 3D raster's rows block, 64 its first page, 128 the ARM9 state's first
 *                       page, 256 the sound unit's first lines (the scheduler's page), 1024 the core's stack's top page
 *                       (perf/core-stack); 0x1f the list before raster-mem, default 0x5c6 since integ/r7);
 *                       corestack=0|1: the core's own stack (default 1; 0: the frames on the OS's stack and its page
 *                       not listed, integ/r7); corepad=N: the
 *                       open machine and its tail N bytes (rounded up to 8) further on in a longer allocation (the
 *                       layout's noise; perf/core-stack); csmark=N: the core's stack painted again after frame N, so
 *                       the close's "core stack: deepest" line counts the later frames only (perf/core-stack);
 *                       r3drows=0: the 3D raster's packed rows in its line ring, not the Core's rows block
 *     profclock=0|1|2 profframes=1   (the autotest's runner, NDS_AUTOTEST: a timed job, docs/CALC-AUTOTEST.md)
 *     memlog=1          CPU=block builds (M7 sram1): "mem: NAME ADDR SIZE" lines for the core's objects at open
 *                       (tools/speed/sram_pages.py names the data pages of the miss ranking with them)
 *     evlog=FILE        CPU=block PC builds: the device event log (interp_glue.cpp; tools/cpu/evlog_diff.py compares two)
 *     slicedbg=MASK slicelo=A slicehi=B   CPU=block PC builds, slices=1: accesses to [A, B) also end the slice (MASK
 *                       bit0 ARM9 stores, bit1 ARM7 stores, bit2 ARM9 loads, bit3 ARM7 loads)
 *     shown=top|bottom|both  nds_core_set_shown: the other screen may come out NULL (hashed and printed as "-",
 *                       dumped black)
 *     gxfast=1|2        with slices=1: geometry commands run without GPU3D_COMMANDS events (1: eager drain;
 *                       2: batched lazy drain keeping WRITERUN_ASM, JIT thunks and geomskip; default 0)
 *     spubatch=N        with slices=1: the SPU decodes its channels up to N samples ahead (spu2; 0/1 = at each sample)
 *     spubatchhle=N     p60/A3 (spu.cpp nds_spu_batch_hle, default 256): windows end at the audible SND HLE's next event
 *                       and, at full length, last up to N samples; 0 = windows of spubatch alone
 *     jitswi7=0         with jit=1: the ARM7's BIOS table calls (SWI 0x1B GetPitchTable, 0x1C GetVolumeTable) through
 *                       the JIT's C case as before, not as a table read in translated code (dec05 arm7; default 1)
 *     jitcut=MASK       with jit=1: the dec06 cpucuts items (cpu_select.h JCUT_*; default all on): 1 the ARM9's wait for
 *                       interrupt and the ARM7's HLE halt SWI in translated code; a clear bit: the C case as before
 *     jitmemreg=MASK    scalar memory and ALU optimizations (src/core/jit/jit.h JMR_*, default 63)
 *     r3demit=0|1|2     the 3D raster writes a pure 3D picture into the target itself (1, default; 2 any picture; EXP-0113,
 *                       src/video/r3d/r3df_lcd.h); the pictures are the same either way
 *     viewmatch=0       the 3D view cache finds a view by its commands only, not by its finished polygons (EXP-0112;
 *                       default 1, the same pictures)
 *     jitfmt=MASK       with jit=1: the block format's cuts (dec06 jitfmt; src/core/jit/jit.h JF_*, default 15): 1 an
 *                       indirect branch's lookaside probe tests the target's budget itself and enters its body, 2 a
 *                       conditional forward B exits in line (sub<c> r12; b<c>) as a backward one does; jit-dense
 *                       (on by default since jit-dense2): 4 the ARM9's push / pop through stub9_spia / spdb, 8 no lr
 *                       constant for a Thumb BL prefix whose suffix follows; jit-dense2, off by default: 16 no kind
 *                       word after an indirect branch's `bl stub_ind_*`
 *     jitio7=MASK       with jit=1: the ARM7's I/O register families served without the C path (dec05 arm7-io; cpu_select.h
 *                       JIO7_*, default 255 = all: 1 the sound registers' reads, 2 their writes, 4 the timers' writes,
 *                       8 SPI, 16 RCNT / EXTKEYIN / RTC, 32 DISPSTAT writes, 64 IPCFIFORECV, 128 AUXSPI); a clear bit: the C path
 *     jitio7skip=A[,B,C,D]  only in the bisect build (make pc|arm-qemu IO7BISECT=1): ARM7 accesses touching these
 *                       addresses keep the C path, and a family holding one gets no family thunk (TESTING "Bisecting")
 *     spuev=N           with slices=1: one SPU event every N samples, the samples due mixed at it and before every SPU
 *                       register access (ev1, class S: timing differs, default 0 = every sample)
 *     spudefer=N        dec13 (spu.cpp nds_spu_defer, default 256, 32 before p60/A3; loose slice mode): while the ARM7 is halted and no
 *                       capture unit runs, a sample event defers up to N decoded or silent samples (exact); 0 = off
 *     dmanow=1          with slices=1: a DMA's start runs at its trigger's time, not one cycle later (ev1, class S)
 *     loose=0|1         dec11 (core.cpp nds_loose, default 1): with slices=1 the calculator's loose timing: gxfast=2
 *                       unless gxfast=1, silent mode 2 when silent, dmanow=1, card words ready at once; 0: exact
 *     spusilent=N       spu3 silent mode: 1 = nothing decoded, mixed or captured, the registers as when mixing, an SPU
 *                       event every sample (the same timing); 2 = also one SPU event only at the next one-shot end
 *                       (slices=1 only: timing differs; else 1). With audio=1 / wav= the open gets no NDS_OPT_AUDIO
 *                       (a ring would switch it off): nothing drained, the PCM hash over nothing. spusilent=1 is
 *                       FE_API 7's NDS_OPT_SPU_SILENT; 2 sets spu.cpp's nds_spu_silent
 *     spumix=F          FE_API 7: nds_core_spu_silent(0) after frame F (mixing from the next sample; audio=1 drains it)
 *     spumute=F         FE_API 7: nds_core_spu_silent(1) after frame F (the calculator's Sound Off mid-game)
 *     arm7fast=N        dec09 arm7hle (hle_arm7.cpp nds_arm7_fast): 0 off, 1 the default (the silent ARM7 fast path:
 *                       the NitroSDK SND HLE, ARM7 timers 64x slow while it answers, idle IRQ/IPC gating), >= 2 a
 *                       mask of hle_arm7.h ARM7F_*; given, an "arm7fast ..." line of hle_arm7.h Arm7FastStats follows
 *     evprobe=N         EVPROBE=1 builds (ev1): no-op events to price one (core.cpp nds_ev_probe; FINDINGS Part 24)
 *     r3d=exact|fast|oracle  the 3D rasteriser (nds_r3d_mode, src/video/r3d/r3df.h): exact (r3d, NooDS bit-exact,
 *                       the default), fast (r3df), oracle (exact with DISP3DCNT bit 4, anti-aliasing, masked)
 *     r3dwalk2=0        the fast mode without its stepping walker (every polygon by the band walker; same pictures);
 *                       r3dwalk2=2: the stepping walker in every frame (1, the default: where its polygons are most)
 *                       r3dwalk2=1025: the small-polygon path off (r3df.h R3DF_SMALL_OFF; =0001 for an equal-length
 *                       A/B; same pictures: src/video/r3d/r3df_raster.c r3df_small_poly)
 *     r3ddirect=0       the fast mode with every frame's colour through its ring and the copy (1, the default: frames
 *                       with edge marking and blending and no fog draw it straight into the output; same pictures)
 *     scanpalette=N   one-word packed scan, off (0), immediate RGBA (1), indexed output (2, default).
 *     scanstream=MASK  packed scan axis-aligned UVs (1), opaque singletons (2), fast profiles (4), default 7.
 *     scancuts=MASK     ARM packed scan: wide perspective (1), mixed alpha tiles (2), default 3.
 *                       With either bit clear the respective rows use the scalar reference.
 *     r3dcuts=MASK      the fast mode's exact cuts of lane dec06-rastcuts (r3df.h R3DF_CUT_*, default all on): a bit
 *                       clear turns that one off (the pictures are the same either way); r3dcuts=0 all off;
 *                       r3dcuts=1 turns off bit 1, the one-pass white W kernels (lane dec11-wpass)
 *     r3dstats=1        print the fast mode's counters at exit; r3dwatch=1 also counts the frames whose textures or
 *                       VRAM mapping changed after the batch (nds_r3d_watch)
 *     layer3d=1         with dump=: also write the 3D layer (Gpu3DRenderer's colour words, 256x192 x 4 bytes) as
 *                       PREFIX_fNNNN.3d
 *     render=N          frameskip: draw frame F only when F % N == 0 (nds_core_set_render); skipped frames print
 *                       "-" for both screens. After the run a "video ..." line gives the core's counters
 *                       (noods_video_stats: effective captures, lines drawn) when the core has them
 *     geomskip=1        geom2: tell the core 8 frames ahead which frames render=N will draw
 *                       (FE_API 6 nds_core_set_render_ahead), so it skips the 3D geometry of 3D frames never shown (with
 *                       shown=, those whose screen is hidden too); a "geom ..." line after the run gives its counters.
 *                       geomskip=2: a random mask instead (a wrong plan: the core must build what it skipped
 *                       whenever the picture needs it; the pictures stay those of render=N)
 *     geomskim=0|1      dec05-geom: the geometry engine's skim (polygons that follow one dropped beyond a clip plane
 *                       tested with one linear form instead of transformed; exact) off or on (the default: on); with
 *                       the argument given a "geomskim ..." line after the run gives its counters
 *     geomdirect=0|1    geom-eager: the fast timing's eager path executes each GXFIFO command when its last word comes
 *                       (gpu_3d.cpp directRun; exact) instead of through the ring at the next drain (0, the referee);
 *                       default on
 *     gxq=0|1           geom-lazy: the ARM9 JIT's GXFIFO store thunk holds the words of a recorded stretch in a
 *                       31-word stage (gpu_3d.cpp gxqClose) delivered at the next geometry access; exact) off or on
 *                       (the default: on); read when the thunk is made
 *     geomws=0|1        dec05-gasm: finishList's W shifts made when the polygons are added (gpu_3d.cpp wsSide; exact)
 *                       off or on (the default: on)
 *     geomskimpays=N    dec06-geomcuts: a skim over a recording (the build's) of fewer than N polygons makes the engine
 *                       pass over the next dropped polygons (default 1; 8 = the eager skim's rule, the old one; exact)
 *     geomskimdiff=0|1  dec06-geomcuts: the skim over a recording takes VTX_DIFF (default 1; exact)
 *   Output: "frame N top=H bottom=H" lines, then
 *     "done frames=N top=H bottom=H all=H"   (H: FNV-1a 32 over the internal framebuffer words; all: over every frame)
 *     with audio on, "done ... all=H audio=H frames=N" appended (H: FNV-1a 32 over the PCM bytes, L then R, s16 little
 *     endian; N: stereo frames drained). Frames from measure=N on are drained but not hashed, counted or written
 *     (the speed harness times the core, not the hash)
 *   Exit: 0 ok, 2 bad arguments, 3 ROM or core open failure. */
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "fe_api.h"
#ifdef NDS_CALIB_FIXTURE
#include "romsrc.h"
int calib_rom_open(const char *path, nds_options_t *opt);
#else
#include "rom_flat.h"
#endif
#ifdef NDS_CPU_BLOCK
#include "../core/cpu/cpu_select.h"   /* cpu=noods|block, lockstep=1 (M3a block interpreter builds) */
#endif

typedef struct { uint32_t from, to, key; int touch; uint32_t x, y; } key_range_t;

static key_range_t *ranges;
static size_t nranges, capranges;
static uint32_t *dump_frames;
static size_t ndump, capdump;
static const char *out_prefix = "headless";
static int quiet, hash_all;
static int hash_565, strips_on, present_on;   /* draw5: hash=565, strips=1, present=1 */
#ifdef NDS_PRESENT_MODEL
void present_model_init(unsigned mhz, unsigned every);
void present_model_frame(const nds_frame_t *f);
void present_model_report(void);
void present_model_latch_auto(int geometry_ahead);
static unsigned device_mhz = 432;
static int device_present, device_auto, device_clock_set;
/* dec12-calib: the logger's time buckets (src/prof) on the model's clock: profclock=1 starts them with
 * prof_model_clock, whose hook the ARM926 plugin's profclock= fills with its cycle counter; each measured frame's
 * buckets are kept and printed at the end as "pbucket FRAME DRAWN cpu evt ... menu | swch tasks gxin" (model cycles) */
#include "../prof/prof.h"
extern int present_model_drawn;   /* present_device.c: the frame just presented was shown */
static int prof_model_on;
#define PM_FRAMES 2048
static uint32_t pm_t[PM_FRAMES][PB_COUNT], pm_c[PM_FRAMES][3], pm_f[PM_FRAMES];
static uint8_t pm_d[PM_FRAMES];
static unsigned pm_n;
#ifdef NDS_CALIB_FIXTURE
/* Successful fixture reads and actual compressed bytes, after the opening reads. */
static uint32_t pm_io[PM_FRAMES][6], pm_reads, pm_bytes;
#endif
__attribute__((noinline, noclone, noipa)) void prof_model_clock_hook(uint32_t *box)
{
    __asm__ volatile ("" : : "r" (box) : "memory");
}
static uint32_t prof_model_clock(void)
{
    static volatile uint32_t box;
    prof_model_clock_hook((uint32_t *) &box);
    return box;
}
/* logger-off: profclock=0 models the calculator's default logger (proflog.c proflog_buckets(0)): no buckets, nothing
 * wrapped, one clock read a frame (proflog_frame's); its pbucket line holds the frame's cycles in the cpu column */
static uint32_t pm_last;
static void prof_model_frame(uint32_t n, uint32_t first)
{
    uint32_t t[PB_COUNT], c[PC_COUNT];
    if (prof_model_on == 3) {
        uint32_t now = prof_model_clock();
        memset(t, 0, sizeof t);
        memset(c, 0, sizeof c);
        t[PB_CPU] = now - pm_last;
        pm_last = now;
    } else
        prof_take(t, c);
#ifdef NDS_CALIB_FIXTURE
    romsrc_drive_stats io;
    romsrc_drive_stats_get(&io);
    uint32_t reads = io.reads - pm_reads, bytes = io.bytes - pm_bytes;
    pm_reads = io.reads;
    pm_bytes = io.bytes;
#endif
    if (n <= first || pm_n >= PM_FRAMES) return;   /* (the first mark's take ends the warm-up) */
    memcpy(pm_t[pm_n], t, sizeof t);
    pm_c[pm_n][0] = c[PC_SWITCHES];
    pm_c[pm_n][1] = c[PC_TASKS];
    pm_c[pm_n][2] = c[PC_GX_WORDS];
#ifdef NDS_CALIB_FIXTURE
    pm_io[pm_n][0] = c[PC_ROM_READS];
    pm_io[pm_n][1] = c[PC_ROM_MISS];
    pm_io[pm_n][2] = c[PC_ROM_KB];
    pm_io[pm_n][3] = c[PC_NDZ_PAGES];
    pm_io[pm_n][4] = reads;
    pm_io[pm_n][5] = bytes;
#endif
    pm_d[pm_n] = (uint8_t) present_model_drawn;
    pm_f[pm_n++] = n;
}
static void prof_model_print(void)
{
    for (unsigned k = 0; k < pm_n; k++) {
        printf("pbucket %u %u", (unsigned) pm_f[k], (unsigned) pm_d[k]);
        for (int b = 0; b < PB_COUNT; b++) printf(" %u", (unsigned) pm_t[k][b]);
        printf(" | %u %u %u", (unsigned) pm_c[k][0], (unsigned) pm_c[k][1], (unsigned) pm_c[k][2]);
#ifdef NDS_CALIB_FIXTURE
        for (unsigned i = 0; i < sizeof pm_io[k] / sizeof pm_io[k][0]; i++)
            printf(" %u", (unsigned) pm_io[k][i]);
#endif
        putchar('\n');
    }
}
#endif
static uint32_t measure_from = 0xFFFFFFFFu;
static uint32_t all_hash = 2166136261u, last_top, last_bot;
static uint32_t last_frame_no;
static struct { uint32_t frame; const char *path; } saves[16];
static size_t nsaves;
static int audio_on;
#ifdef NDS_PRESENT_MODEL
static uint32_t model_audio_frames;
#endif
static int spu_silent;                      /* spu3: spusilent=N */
static uint32_t spu_mute_at = 0xFFFFFFFFu;   /* dec09 arm7hle: spumute=F: nds_core_spu_silent(1) after frame F */
static uint32_t spu_mix_at = 0xFFFFFFFFu;   /* spu3: spumix=F: mixing from the frame after F (nds_core_spu_silent(0)) */
static const char *wav_path;
static FILE *wav_file;
static uint32_t audio_hash = 2166136261u, audio_frames;
static int16_t audio_buf[8192 * 2];

static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t) v; p[1] = (uint8_t) (v >> 8); p[2] = (uint8_t) (v >> 16); p[3] = (uint8_t) (v >> 24); }

static void wav_header(FILE *f, uint32_t data_bytes)
{
    uint8_t h[44] = { 'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 2, 0 };
    memcpy(h + 36, "data", 4);
    put32(h + 4, 36 + data_bytes);
    put32(h + 24, NDS_AUDIO_RATE);
    put32(h + 28, NDS_AUDIO_RATE * 4);
    h[32] = 4; h[34] = 16;
    put32(h + 40, data_bytes);
    fwrite(h, 1, sizeof h, f);
}

/* Empty the core's sound ring; keep it (hash, count, WAV) unless the frame is timed */
static void drain_audio(int keep)
{
    uint32_t got;
    while ((got = nds_core_audio_read(audio_buf, 8192)) != 0) {
        if (!keep) continue;
        const uint8_t *b = (const uint8_t *) audio_buf;
        for (uint32_t i = 0; i < got * 4; i++) audio_hash = (audio_hash ^ b[i]) * 16777619u;
        audio_frames += got;
        if (wav_file) fwrite(audio_buf, 4, got, wav_file);
    }
}
static uint32_t render_n = 1;

/* The NooDS core's video counters (src/noods/devices.h); weak, so the stub core links without them */
typedef struct { uint32_t frames, capture_frames, capture_lines, late_3d_lines, lines_2d[2], lines_3d, partial; } video_stats_t;
extern void noods_video_stats(video_stats_t *out) __attribute__((weak));
/* the 3D rasteriser switch and its counters (src/video/r3d/r3df.h); weak for the stub core */
extern int nds_r3d_mode __attribute__((weak));
extern int nds_mem_log __attribute__((weak));
extern int r3df_walk2 __attribute__((weak));    /* the fast rasteriser's stepping walker (r3df.h): r3dwalk2=0 turns it off */
extern int r3df_direct __attribute__((weak));   /* the fast rasteriser's direct colour (r3df.h): r3ddirect=0 turns it off */
extern int r3df_scan_palette __attribute__((weak));
#include "../video/r3d/r3df_lcd.h"
extern r3df_lcd_t r3df_lcd __attribute__((weak));
extern int nds_r3d_emit __attribute__((weak));   /* r3demit=0|1 (src/video/r3d/r3df_lcd.h) */
extern int r3df_scan_stream __attribute__((weak));
extern int r3df_scan_cuts __attribute__((weak));
extern int r3df_cuts __attribute__((weak));     /* the fast rasteriser's exact cuts (r3df.h R3DF_CUT_*): r3dcuts=MASK */
extern int nds_sram __attribute__((weak));      /* M7 (src/core/sram/sram.c): sram=1 level 1, 2 level 2, 3 TEST, 4 TEST 2 (tables only) */
int sram_active(void) __attribute__((weak));
void sram_quit(void) __attribute__((weak));
const char *sram_state(void) __attribute__((weak));
extern uint32_t nds_sram_data __attribute__((weak));   /* raster-mem: sramdata=MASK (interp_glue.cpp) */
extern uint32_t nds_sram_l3 __attribute__((weak));     /* sraml3=MASK: level 3's pages allowed (sram.h) */
extern uint32_t nds_core_pad __attribute__((weak));    /* perf/core-stack: corepad=N (noods_core.cpp new_core) */
#include "../core/sram/core_stack.h"                     /* perf/core-stack: csmark=N (fe_vblank) */
static uint32_t cs_mark;
extern int nds_r3d_rows __attribute__((weak));          /* raster-mem: r3drows=0|1 (noods_core.cpp) */
extern uint32_t nds_sram_avoid __attribute__((weak));   /* sramavoid=MASK (src/core/sram/sram.h) */
extern uint32_t nds_sram_plan __attribute__((weak));   /* M7: sramplan=MASK, what the mover may take (measurements) */   /* M7 sram1 (interp_glue.cpp): the objects' addresses at open */
extern void noods_draw_stats(uint32_t *out) __attribute__((weak)); /* draw5 (noods_core.cpp): 2 counters */
extern int nds_out565 __attribute__((weak));     /* draw5 (gpu.cpp): out565=1, the shown screens as RGB565 */
static int turn_on = -1;   /* -1: not given */
extern int nds_g2d_again __attribute__((weak));   /* dec05 twod (gpu_2d_g2d.cpp): d3again=0 */
extern int nds_g2d_fast __attribute__((weak));    /* dec09-2dcache (g2d_fast.c): g2dfast=0|1 (default 1) */
extern uint32_t nds_core_d3_again(void) __attribute__((weak));
extern int app_opt_turn __attribute__((weak));   /* the model's frontend (app.c via present_device.c) */
extern int nds_gx_fast __attribute__((weak)); /* gx1 phase 2 (gpu_3d.cpp): gxfast=1 */
/* dec05-geom (gpu_3d.cpp): geomskim=0|1 and the skim's counters */
extern int nds_geom_lazy __attribute__((weak)); /* dec05-geom round 2 (gpu_3d.cpp): geomlazy=0|1 */
extern int nds_geom_direct __attribute__((weak)); /* geom-eager (gpu_3d.cpp directRun): geomdirect=0|1 */
extern int nds_gxq __attribute__((weak)); /* geom-lazy (gpu_3d.cpp gxqClose): gxq=0|1 */
extern int nds_geom_skim __attribute__((weak));
extern int nds_geom_ws __attribute__((weak)); /* dec05-gasm (gpu_3d.cpp wsSide): geomws=0|1 */
extern int nds_geomarm __attribute__((weak)); /* W1.2 (geom_arm.cpp): geomarm=0|1 */
extern int nds_geom_skim_pays __attribute__((weak)); /* dec06-geomcuts (gpu_3d.cpp skimStream): geomskimpays=N */
extern int nds_geom_skim_diff __attribute__((weak)); /* dec06-geomcuts (gpu_3d.cpp skimStream): geomskimdiff=0|1 */
extern int nds_geomfold __attribute__((weak)), nds_geomlogs __attribute__((weak)),
           nds_dlreclaim __attribute__((weak)), nds_dlquads __attribute__((weak)),
           nds_dlretry __attribute__((weak)), nds_dlcache __attribute__((weak)),
           nds_dlcull __attribute__((weak)), nds_gx32 __attribute__((weak)),
           nds_dlcoal __attribute__((weak)), nds_dlwatch __attribute__((weak));
extern uint32_t nds_dl_nomem __attribute__((weak));
extern void nds_geom_skim_stats(uint32_t *out) __attribute__((weak));
static int geom_skim_report;
extern int nds_memo __attribute__((weak)); /* dec05 memo (src/core/cpu/irq_memo.h): memo=0|1|2 */
extern int nds_memo_x __attribute__((weak)); /* memox bit 0 idle line batching, bit 1 running IRQ replay, bit 2 idle ranges across SPU refills */
extern uint32_t nds_memo_full __attribute__((weak));
extern uint32_t nds_memo_cut __attribute__((weak));
extern int nds_vram_fast __attribute__((weak)); /* vramfast=0 uses the full VRAMCNT rebuild */
extern uint32_t nds_spu_batch __attribute__((weak)); /* spu2 (spu.cpp): spubatch=N, slice mode's mixing window */
extern uint32_t nds_spu_batch_hle __attribute__((weak)); /* p60/A3 (spu.cpp): spubatchhle=N, the windows the SND HLE bounds */
extern int nds_dma_now __attribute__((weak)); /* ev1 (dma.cpp): dmanow=1, slice mode's DMA starts without the +1 */
extern int nds_loose __attribute__((weak)); /* dec11 (core.cpp): loose=0|1, the calculator's loose timing (default 1) */
extern uint32_t nds_spu_events __attribute__((weak)); /* ev1 (spu.cpp): spuev=N, slice mode's SPU event every N samples */
extern uint32_t nds_spu_defer __attribute__((weak)); /* dec13 (spu.cpp): spudefer=N, the deferred samples while the ARM7 is halted */
extern uint32_t nds_spu_silent __attribute__((weak)); /* spu3 (spu.cpp): spusilent=N, nothing mixed without a sound ring */
extern int nds_arm7_fast __attribute__((weak)); /* dec09 arm7hle (hle_arm7.cpp): arm7fast=0|1 (default 1 when silent+slices) */
extern uint32_t nds_arm7_fast_stats[7] __attribute__((weak)); /* hle_arm7.h Arm7FastStats: printed after an arm7fast= run */
static int arm7fast_given;
/* The audible ARM7 SND HLE's switches (snd_hle.cpp nds_snd_hle_cli: sndhle=0|1|2, sndfail=N, sndforget=1; PC builds
 * also sndphase=1, sndshadow=1) and its lines after the run (nds_snd_hle_report: "sndhle ...", "snd_shadow ...") */
extern int nds_snd_hle_cli(const char *a) __attribute__((weak));
extern void nds_snd_hle_report(void) __attribute__((weak));
extern int nds_state_old __attribute__((weak)); /* noods_core.cpp: stateold=1, not on the calculator */
extern int nds_ev_probe __attribute__((weak)); /* ev1 (core.cpp): evprobe=N, no-op events for measuring */
extern int nds_r3d_watch __attribute__((weak));
extern void r3df_stats_print(void) __attribute__((weak));
extern const uint32_t *noods_3d_layer(void) __attribute__((weak));
static int r3d_stats_on, layer3d_on;
/* geom2 (fe_api.h): geomskip=1 */
typedef struct { uint32_t swaps, skipped_swaps, replays_in, replays_out, replay_cmds, ramcount_reads, ramcount_replays,
                 record_full, snapshots, record_fail, record_max, replays;
                 uint32_t skip_tests, skip_mtx_reads, catch_ups, catch_up_ops, compactions, compact_run, compact_full,
                 stat_clears; } geom_stats_t;
extern void noods_geom_stats(geom_stats_t *out) __attribute__((weak));
static int geom_skip;
/* bit k: frame f + k will be drawn (render=N) */
static uint32_t ahead_mask(uint32_t f)
{
    uint32_t m = 0;
    if (geom_skip == 2) { uint32_t x = f * 2654435761u; x ^= x >> 13; x *= 0x5bd1e995u; return (x ^ (x >> 15)) & 0xFF; }
    if (geom_skip == 3) return 0; /* dec05-geom round 2: every stretch planned as skipped, built when it is read */
    for (uint32_t k = 0; k < 8; k++) m |= (uint32_t) ((f + k) % render_n == 0) << k;
    return m;
}

static uint32_t fnv(const uint32_t *p, size_t n, uint32_t h)
{
    for (size_t i = 0; i < n; i++) {
        uint32_t v = p[i];
        h = (h ^ (v & 0xFF)) * 16777619u;
        h = (h ^ ((v >> 8) & 0xFF)) * 16777619u;
        h = (h ^ ((v >> 16) & 0xFF)) * 16777619u;
        h = (h ^ (v >> 24)) * 16777619u;
    }
    return h;
}

static const struct { const char *name; uint32_t bit; } key_names[] = {
    { "a", NDS_KEY_A }, { "b", NDS_KEY_B }, { "select", NDS_KEY_SELECT }, { "start", NDS_KEY_START },
    { "right", NDS_KEY_RIGHT }, { "left", NDS_KEY_LEFT }, { "up", NDS_KEY_UP }, { "down", NDS_KEY_DOWN },
    { "r", NDS_KEY_R }, { "l", NDS_KEY_L }, { "x", NDS_KEY_X }, { "y", NDS_KEY_Y }
};

static int add_range(key_range_t r)
{
    if (nranges == capranges) {
        capranges = capranges ? capranges * 2 : 64;
        ranges = realloc(ranges, capranges * sizeof *ranges);
        if (!ranges) return 0;
    }
    ranges[nranges++] = r;
    return 1;
}

static int parse_keys(const char *spec)
{
    char *copy = strdup(spec), *save = NULL;
    if (!copy) return 0;
    int ok = 1;
    for (char *item = strtok_r(copy, ",", &save); item && ok; item = strtok_r(NULL, ",", &save)) {
        unsigned from, to;
        char rest[128];
        if (sscanf(item, "%u-%u:%127s", &from, &to, rest) != 3) {
            if (sscanf(item, "%u:%127s", &from, rest) != 2) { ok = 0; break; }
            to = from;
        }
        unsigned period = 0, length = 0;
        char *at = strchr(rest, '@');
        if (at) {
            if (sscanf(at + 1, "%u/%u", &period, &length) != 2 || !period || !length) { ok = 0; break; }
            *at = 0;
        }
        char *ksave = NULL;
        for (char *k = strtok_r(rest, "+", &ksave); k && ok; k = strtok_r(NULL, "+", &ksave)) {
            key_range_t r = { from, to, 0, 0, 0, 0 };
            if (!strncmp(k, "touch/", 6)) {
                r.touch = 1;
                if (sscanf(k + 6, "%u/%u", &r.x, &r.y) != 2 || r.x >= NDS_SCREEN_W || r.y >= NDS_SCREEN_H) { ok = 0; break; }
            } else {
                size_t i;
                for (i = 0; i < sizeof key_names / sizeof *key_names; i++)
                    if (!strcmp(k, key_names[i].name)) { r.key = key_names[i].bit; break; }
                if (i == sizeof key_names / sizeof *key_names) { ok = 0; break; }
            }
            if (!period) { ok = ok && add_range(r); continue; }
            for (unsigned f = from; f <= to; f += period) {
                r.from = f;
                r.to = f + length - 1 < to ? f + length - 1 : to;
                ok = ok && add_range(r);
            }
        }
    }
    free(copy);
    return ok;
}

static int parse_dump(const char *spec)
{
    char *copy = strdup(spec), *save = NULL;
    if (!copy) return 0;
    for (char *t = strtok_r(copy, "+", &save); t; t = strtok_r(NULL, "+", &save)) {
        if (!isdigit((unsigned char) t[0])) { free(copy); return 0; }
        if (ndump == capdump) {
            capdump = capdump ? capdump * 2 : 16;
            dump_frames = realloc(dump_frames, capdump * sizeof *dump_frames);
            if (!dump_frames) { free(copy); return 0; }
        }
        dump_frames[ndump++] = (uint32_t) strtoul(t, NULL, 10);
    }
    free(copy);
    return 1;
}

/* ---- draw5: the RGB565 forms of a frame (FE_API 8) and the calculator's way to the LCD as a cost model ---- */
static uint16_t strip_pic[2][NDS_SCREEN_W * NDS_SCREEN_H];   /* the strips of the frame being run, when kept */
static uint16_t conv_pic[2][NDS_SCREEN_W * NDS_SCREEN_H];    /* hash=565 / present=1: fb as RGB565 */
static uint16_t model_screen[320 * 240];                     /* the frontend's landscape buffer */
static uint16_t model_lcd[240 * 320] __attribute__((aligned(32)));   /* the portrait buffer (never read) */
static uint32_t next_n, have_next, strip_calls, strip_frames;
static int dump_wanted(uint32_t n)
{
    for (size_t i = 0; i < ndump; i++)
        if (dump_frames[i] == n) return 1;
    return 0;
}

/* src/app/layout.c conv_rgb6_to_565 (the frontend's conversion) */
static void fe_conv565(const uint32_t *src, uint16_t *dst, uint32_t n)
{
    uint32_t *d = (uint32_t *) (void *) dst;
    for (uint32_t i = 0; i < n; i += 2) {
        uint32_t a = src[i], b = src[i + 1];
        uint32_t pa = ((a << 10) & 0xF800) | (a & 0x0FC0) >> 1 | ((a >> 13) & 0x1F);
        uint32_t pb = ((b << 10) & 0xF800) | (b & 0x0FC0) >> 1 | ((b >> 13) & 0x1F);
        *d++ = pa | pb << 16;
    }
}

/* src/app/rotate.c rotate_strip's usual piece (a band of 8 lines at an even line): each column becomes 8 pixels
 * side by side in LCD row x, one STM of 4 words; pixel (x, y) goes to column 239 - y of row x */
static void fe_model_turn(const uint16_t *src, int src_pitch, int x, int y, int w, int h, uint16_t *dst)
{
    const uint16_t *s = src;
    uint32_t *d = (uint32_t *) (void *) (dst + x * 240 + (240 - y - h));
    const int p = src_pitch;
    if (h == 2) {   /* (strips of 2 or 4 lines: one or two words a column) */
        for (int i = 0; i < w; i++, s++, d += 240 / 2) d[0] = s[p] | ((uint32_t) s[0] << 16);
        return;
    }
    if (h == 4) {
        for (int i = 0; i < w; i++, s++, d += 240 / 2) {
            uint32_t a = s[3 * p] | ((uint32_t) s[2 * p] << 16), b = s[p] | ((uint32_t) s[0] << 16);
#if defined(__arm__)
            register uint32_t r4 __asm__("r4") = a;
            register uint32_t r5 __asm__("r5") = b;
            __asm__ volatile ("stmia %0, {%1, %2}" : : "r" (d), "r" (r4), "r" (r5) : "memory");
#else
            d[0] = a; d[1] = b;
#endif
        }
        return;
    }
    for (int i = 0; i < w; i++, s++, d += 240 / 2) {
        uint32_t a = s[7 * p] | ((uint32_t) s[6 * p] << 16), b = s[5 * p] | ((uint32_t) s[4 * p] << 16);
        uint32_t c = s[3 * p] | ((uint32_t) s[2 * p] << 16), e = s[1 * p] | ((uint32_t) s[0] << 16);
#if defined(__arm__)
        register uint32_t r4 __asm__("r4") = a;
        register uint32_t r5 __asm__("r5") = b;
        register uint32_t r6 __asm__("r6") = c;
        register uint32_t r7 __asm__("r7") = e;
        __asm__ volatile ("stmia %0, {%1, %2, %3, %4}" : : "r" (d), "r" (r4), "r" (r5), "r" (r6), "r" (r7) : "memory");
#else
        d[0] = a; d[1] = b; d[2] = c; d[3] = e;
#endif
    }
}

/* strips=1: the sink. The strip goes onto the LCD at the 1:1 layout's place (32, 24); it is kept as a picture only
 * for frames that are hashed or dumped (the copy is not part of the calculator's path) */
static void fe_strip_sink(int screen, int y, int lines, const uint16_t *pix)
{
    strip_calls++;
    fe_model_turn(pix, NDS_SCREEN_W, 32, 24 + y, NDS_SCREEN_W, lines, model_lcd);
    if (!have_next || next_n < measure_from || hash_all || dump_wanted(next_n))
        memcpy(strip_pic[screen] + y * NDS_SCREEN_W, pix, (size_t) lines * NDS_SCREEN_W * 2);
}

/* present=1: what src/app does with a drawn screen today (app.c fe_vblank and present, layout.c blit_1x,
 * platform_nspire.c turn_rects) */
static void fe_model_present(const nds_frame_t *f)
{
    for (int s = 0; s < 2; s++) {
        if (f->rgb565[s]) memcpy(conv_pic[s], f->rgb565[s], sizeof conv_pic[s]);
        else if (f->fb[s]) fe_conv565(f->fb[s], conv_pic[s], NDS_SCREEN_W * NDS_SCREEN_H);
        else continue;
        for (int y = 0; y < NDS_SCREEN_H; y++)
            memcpy(model_screen + (24 + y) * 320 + 32, conv_pic[s] + y * NDS_SCREEN_W, NDS_SCREEN_W * 2);
        for (int y = 0; y < NDS_SCREEN_H; y += 8)
            fe_model_turn(model_screen + (24 + y) * 320 + 32, 320, 32, 24 + y, NDS_SCREEN_W, 8, model_lcd);
    }
}

/* turn=1 (dec05 twod): each screen's portrait buffer, its DS pixel (0, 0) at (32, 24) of the 320 x 240 picture, i.e.
 * column 239 - 24 of LCD line 32; the last picture of each screen as RGB565 (taken back from the buffer, or a frame's
 * rgb565 when the core handed one over) */
static uint16_t turn_lcd[2][240 * 320] __attribute__((aligned(32)));
static uint16_t turn_pic[2][NDS_SCREEN_W * NDS_SCREEN_H];
static uint16_t *turn_dst(int s) { return turn_lcd[s] + 32 * 240 + 239 - 24; }
static void turn_set(void)
{
    for (int s = 0; s < 2; s++)
        if (nds_core_set_turn(s, turn_dst(s), 240)) { fprintf(stderr, "turn=1: target refused\n"); exit(3); }
}
/* every frame: the picture of each screen kept in turn_pic whichever way it came */
static uint32_t turn_count[3];   /* frames by nds_core_turned: 0 (rgb565 or none), SAME, TURNED (both screens) */
static void turn_frame(const nds_frame_t *f)
{
    for (int s = 0; s < 2; s++) {
        int t = nds_core_turned(s);
        if (t || f->rgb565[s]) turn_count[t]++;
        if (t == 2) {   /* NDS_TURNED */
            const uint16_t *d = turn_dst(s);
            for (int y = 0; y < NDS_SCREEN_H; y++)
                for (int x = 0; x < NDS_SCREEN_W; x++) turn_pic[s][y * NDS_SCREEN_W + x] = d[x * 240 - y];
        } else if (!t && f->rgb565[s]) memcpy(turn_pic[s], f->rgb565[s], sizeof turn_pic[s]);
    }
}

/* the frame's picture of screen s as RGB565 in whichever form it came (fb converted only when conv), or NULL */
static const uint16_t *pic565(const nds_frame_t *f, int s, int conv)
{
    if (turn_on && nds_core_turned(s)) return turn_pic[s];
    if (f->rgb565[s]) return f->rgb565[s];
    if ((f->strips >> s) & 1) return strip_pic[s];
    if (f->fb[s] && conv) { fe_conv565(f->fb[s], conv_pic[s], NDS_SCREEN_W * NDS_SCREEN_H); return conv_pic[s]; }
    return NULL;
}

static uint32_t fnv16(const uint16_t *p, size_t n, uint32_t h)
{
    for (size_t i = 0; i < n; i++) {
        h = (h ^ (p[i] & 0xFF)) * 16777619u;
        h = (h ^ (p[i] >> 8)) * 16777619u;
    }
    return h;
}

static void write_ppm(uint32_t frame, const nds_frame_t *f)
{
    char path[512];
    snprintf(path, sizeof path, "%s_f%04u.ppm", out_prefix, (unsigned) frame);
    FILE *o = fopen(path, "wb");
    if (!o) { fprintf(stderr, "cannot write %s\n", path); return; }
    fprintf(o, "P6\n%d %d\n255\n", NDS_SCREEN_W, NDS_SCREEN_H * 2);
    for (int s = 0; s < 2; s++)
    {
        const uint16_t *p5 = f->fb[s] ? NULL : pic565(f, s, 0);   /* draw5: a screen that came as RGB565 */
        for (size_t i = 0; i < (size_t) NDS_SCREEN_W * NDS_SCREEN_H; i++) {
            uint32_t v = f->fb[s] ? f->fb[s][i] : 0;   /* (NULL: not drawn: black) */
            uint8_t px[3];
            for (int c = 0; c < 3; c++) {
                uint32_t c6 = (v >> (6 * c)) & 0x3F;
                px[c] = (uint8_t) (c6 << 2 | c6 >> 4);
            }
            if (p5) {
                uint32_t r = p5[i] >> 11, g = (p5[i] >> 5) & 0x3F, b = p5[i] & 0x1F;
                px[0] = (uint8_t) (r << 3 | r >> 2); px[1] = (uint8_t) (g << 2 | g >> 4); px[2] = (uint8_t) (b << 3 | b >> 2);
            }
            fwrite(px, 1, 3, o);
        }
    }
    fclose(o);
}

extern int g2d_turn8_on __attribute__((weak));   /* (src/video/g2d.h) */

#ifdef NDS_AUTOTEST
/* ---- a timed job (profclock=0|1|2 with measure=N; autotest.h, docs/CALC-AUTOTEST.md "Timed jobs") ----
 * The frames after measure=N's, each from the mark at the end of the one before to its own, in the logger's buckets
 * (src/prof; 1 detailed as in the speed test, 2 as in a game, 0 none: one clock read a frame, the frame's true time).
 * The runner's own part of a frame (the sound drained, the hook) is in "aud" and "input", not in "cpu". */
#include "../prof/prof.h"
#include "autotest.h"
int headless_timing;
#ifndef _TINSPIRE
/* the model's clock: the ARM926 plugin writes its cycles at this function's first instruction (profclock=) */
__attribute__((noinline, noclone, noipa)) void prof_model_clock_hook(uint32_t *box)
{
    __asm__ volatile ("" : : "r" (box) : "memory");
}
uint32_t autotest_clock(void)
{
    static volatile uint32_t box;
    prof_model_clock_hook((uint32_t *) &box);
    return box;
}
int autotest_clock_begin(void) { return 1; }
const char *autotest_clock_end(void) { return NULL; }
uint64_t autotest_cycles(uint64_t counts) { return counts; }
#endif
#define TF_MOST 4096
static int timed = -1, tf_lines;   /* timed: profclock=, -1 none; tf_lines: profframes=1, a line for every frame too */
static uint32_t tf_total[TF_MOST], tf_n, tf_over, tf_last;
static uint64_t tf_sum[PB_COUNT], tf_ends[PB_COUNT], tf_count[PC_COUNT];
static uint32_t (*tf_each)[PB_COUNT];   /* (profframes=1 only) */

static void timed_frame(uint32_t n)
{
    uint32_t t[PB_COUNT] = { 0 }, c[PC_COUNT] = { 0 }, e[PB_COUNT] = { 0 }, all = 0;
    if (timed) {
        prof_take(t, c);
        prof_take_ends(e);
        for (int b = 0; b < PB_COUNT; b++) all += t[b];
    } else {
        uint32_t now = autotest_clock();
        all = now - tf_last;
        tf_last = now;
    }
    if (n <= measure_from) return;   /* (the first mark ends the frames before) */
    if (tf_n >= TF_MOST) { tf_over++; return; }
    if (tf_each) memcpy(tf_each[tf_n], t, sizeof t);
    tf_total[tf_n++] = all;
    for (int b = 0; b < PB_COUNT; b++) { tf_sum[b] += t[b]; tf_ends[b] += e[b]; }
    for (int k = 0; k < PC_COUNT; k++) tf_count[k] += c[k];
}

static int by_value(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *) a, y = *(const uint32_t *) b;
    return x < y ? -1 : x > y;
}

/* "note" lines, so that a golden compare leaves them out. Everything in CPU cycles: ms at F MHz = cycles / F / 1000 */
static void timed_print(void)
{
    if (!tf_n) return;
    if (tf_each)
        for (uint32_t k = 0; k < tf_n; k++) {
            printf("note pframe %lu", (unsigned long) (measure_from + 1 + k));
            for (int b = 0; b < PB_COUNT; b++) printf(" %lu", (unsigned long) autotest_cycles(tf_each[k][b]));
            putchar('\n');
        }
    uint64_t sum = 0;
    for (uint32_t k = 0; k < tf_n; k++) sum += tf_total[k];
    qsort(tf_total, tf_n, sizeof tf_total[0], by_value);
    uint32_t p95 = tf_total[(tf_n * 95u + 99u) / 100u - 1];
    printf("note timing profclock %d first %lu frames %lu mean %lu p95 %lu max %lu\n", timed, (unsigned long) (measure_from + 1),
           (unsigned long) tf_n, (unsigned long) autotest_cycles(sum / tf_n), (unsigned long) autotest_cycles(p95),
           (unsigned long) autotest_cycles(tf_total[tf_n - 1]));
    if (!timed) return;
    /* a bucket's cycles a frame, and the switches' ends in it a thousand frames (prof.h prof_ends: each is half a
     * switch's cost, which the "switch" line has in cycles x 1000) */
    for (int b = 0; b < PB_COUNT; b++)
        printf("note bucket %s %lu ends %lu\n", prof_bucket_names[b], (unsigned long) autotest_cycles(tf_sum[b] / tf_n),
               (unsigned long) (tf_ends[b] * 1000u / tf_n));
    printf("note switch %lu\n", (unsigned long) autotest_cycles(prof_measure_switch(2000)));
    printf("note counts");
    for (int k = 0; k < PC_COUNT; k++) printf(" %s %lu", prof_counter_names[k], (unsigned long) (tf_count[k] / tf_n));
    putchar('\n');
}
#endif

/* The mark WI-3's plugin watches: a call the plugin can hook by address. */
__attribute__((noinline)) void timing_frame_mark(uint32_t frame_no) { __asm__ volatile ("" : : "r" (frame_no)); }

/* Latch the scripted input for frame n (keys= ranges are in absolute frame numbers) */
static void latch_input(uint32_t n)
{
    uint32_t keys = 0, tx = 0, ty = 0;
    int touch = 0;
    for (size_t i = 0; i < nranges; i++) {
        const key_range_t *r = &ranges[i];
        if (n < r->from || n > r->to) continue;
        if (r->touch) { touch = 1; tx = r->x; ty = r->y; }
        else keys |= r->key;
    }
    nds_core_set_keys(keys);
    nds_core_touch(tx, ty, touch);
}

/* The calculator autotest's (src/fe/tns_autotest.c) per-frame call: it keeps its watchdog fed while the job is in its
 * time. Not defined in the PC and qemu builds. */
void headless_frame_hook(uint32_t frame) __attribute__((weak));

int fe_vblank(const nds_frame_t *f)
{
    uint32_t n = f->frame_no;
    last_frame_no = n;
#ifdef NDS_AUTOTEST
    int prof_was = prof_switch(PB_INPUT);
    if (timed >= 0 && n >= measure_from) headless_timing = 1;
#endif
    if (headless_frame_hook) headless_frame_hook(n);
    /* perf/core-stack: csmark=N, the core's stack painted again after frame N (between frames, on the OS's stack): the
     * close's "core stack: deepest" line then counts the frames after N only */
    if (cs_mark && n == cs_mark && cs_len) cs_set((void *) cs_lo, cs_len);
#ifdef NDS_PRESENT_MODEL
    if (device_present) {
        if (audio_on) {
            int prof_was = prof_switch(PB_AUDIO);
            uint32_t frames = nds_core_audio_read(audio_buf, 8192);
            if (n > measure_from) model_audio_frames += frames;
            prof_switch(prof_was);
        }
        int prof_was = prof_switch(PB_PRESENT);   /* dec12-calib: as app.c's fe_vblank (nothing when profclock is off) */
        present_model_frame(f);
        prof_switch(prof_was);
        if (n >= measure_from) timing_frame_mark(n);
        if (prof_model_on && n >= measure_from) prof_model_frame(n, measure_from);
        goto latch;  /* no picture hashing or dumps on this ARM run, including during HUD warmup */
    }
#endif
    if (n >= measure_from) timing_frame_mark(n);
#ifdef NDS_AUTOTEST
    if (timed >= 0 && n >= measure_from) timed_frame(n);
#endif
#if defined(JIT_MEMSIM) && !defined(__arm__)
    { extern void jit_memsim_frame(uint32_t nn), jit_memsim_reset(void);   /* MEMSIM=1: the sizing of guard groups */
      if (n >= measure_from) jit_memsim_frame(n); else jit_memsim_reset(); }
#endif
#if defined(CPUPROF_TRACE) && !defined(__arm__)
    { extern void cpuprof_trace(int t, int m, uint32_t a, uint32_t b, uint32_t c, uint32_t nn);   /* lane cpuprof */
      if (n >= measure_from) cpuprof_trace('F', 0, n, 0, 0, 0); }
#endif
#ifdef NDS_AUTOTEST
    prof_switch(PB_AUDIO);
#endif
    if (audio_on) drain_audio(n < measure_from);
#ifdef NDS_AUTOTEST
    prof_switch(PB_INPUT);
#endif
    if (n == spu_mix_at && nds_core_spu_silent(0)) fprintf(stderr, "spumix: no sound ring\n");   /* FE_API 7 */
    if (n == spu_mute_at) nds_core_spu_silent(1);
    int dumped = dump_wanted(n);
    if (turn_on) turn_frame(f);
    if (present_on) fe_model_present(f);   /* draw5: the usual way to the LCD, in the next frame's timed cost */
    if (f->strips) strip_frames++;
    /* Timed frames (measure=N) are not hashed unless dumped or hash=all: the hash is about 3M host instructions on
     * ARM, which would be counted in the next frame (the "all=" hash then covers the untimed frames only) */
    if (n >= measure_from && !dumped && !hash_all) goto latch;
    {
        char ht[2][12] = { "-", "-" };
        for (int s = 0; s < 2; s++) {
            /* draw5: hash=565, or a screen that came as RGB565 (no fb): over the RGB565 picture */
            const uint16_t *p5 = (hash_565 || !f->fb[s]) ? pic565(f, s, hash_565) : NULL;
            if (!f->fb[s] && !p5) continue; /* not drawn (shown=, render=): not hashed */
            uint32_t h = p5 ? fnv16(p5, (size_t) NDS_SCREEN_W * NDS_SCREEN_H, 2166136261u)
                            : fnv(f->fb[s], (size_t) NDS_SCREEN_W * NDS_SCREEN_H, 2166136261u);
            if (s) last_bot = h; else last_top = h;
            all_hash = (all_hash ^ h) * 16777619u;
            snprintf(ht[s], sizeof ht[s], "%08x", (unsigned) h);
        }
        if (hash_all || (dumped && !quiet)) printf("frame %u top=%s bottom=%s\n", (unsigned) n, ht[0], ht[1]);
    }
    if (dumped) write_ppm(n, f);
    if (dumped && layer3d_on && noods_3d_layer) {
        char path[512];
        snprintf(path, sizeof path, "%s_f%04u.3d", out_prefix, (unsigned) n);
        FILE *o = fopen(path, "wb");
        if (o) { fwrite(noods_3d_layer(), 4, 256 * 192, o); fclose(o); }
    }
    for (size_t i = 0; i < nsaves; i++)
        if (saves[i].frame == n && nds_core_state_save(saves[i].path))
            fprintf(stderr, "savestate %s failed\n", saves[i].path);

latch:
    next_n = n + 1;
    have_next = 1;
    /* latch the scripted input for the next frame */
    latch_input(n + 1);
#ifdef NDS_AUTOTEST
    prof_switch(prof_was);
#endif
#ifdef NDS_PRESENT_MODEL
    if (device_auto) { present_model_latch_auto(geom_skip); return 0; }
#endif
    if (render_n > 1) nds_core_set_render((n + 1) % render_n == 0);
    if (geom_skip) nds_core_set_render_ahead(ahead_mask(n + 2));
    return 0;
}

/* args=FILE is replaced by the words of FILE, which may hold further args= (nested up to 8 deep). */
static char **xv;
static int xn, xcap;
static char *xheld;   /* the args= files read, each with the one before it in front */
static int expand_push(char *w, int depth)
{
    if (strncmp(w, "args=", 5)) {
        if (xn + 2 > xcap) {
            char **nv = realloc(xv, (size_t) (xcap = xcap ? xcap * 2 : 64) * sizeof *xv);
            if (!nv) return -1;
            xv = nv;
        }
        xv[xn++] = w;
        return 0;
    }
    if (depth >= 8) { fprintf(stderr, "args= nested too deep at %s\n", w); return -1; }
    FILE *f = fopen(w + 5, "rb");
    if (!f) { fprintf(stderr, "cannot read %s\n", w + 5); return -1; }
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    char **held = malloc(sizeof *held + (size_t) len + 1);   /* (the words stay in it: xheld, headless_free) */
    if (!held) { fclose(f); return -1; }
    *held = xheld;
    xheld = (char *) held;
    char *buf = (char *) (held + 1);
    if (fread(buf, 1, (size_t) len, f) != (size_t) len) { fclose(f); return -1; }
    buf[len] = 0;
    fclose(f);
    /* split by hand: strtok keeps one position and the recursion below would lose it */
    for (char *q = buf; *q;) {
        while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') q++;
        if (!*q || *q == '#') break;
        char *w2 = q;
        while (*q && *q != ' ' && *q != '\t' && *q != '\r' && *q != '\n') q++;
        if (*q) *q++ = 0;
        if (expand_push(w2, depth + 1)) return -1;
    }
    return 0;
}

static char **expand_args(int argc, char **argv, int *out_argc)
{
    xv = NULL;
    xn = xcap = 0;
    for (int i = 0; i < argc; i++)
        if (expand_push(argv[i], 0)) return NULL;
    if (!xv && !(xv = calloc(1, sizeof *xv))) return NULL;
    xv[xn] = NULL;
    *out_argc = xn;
    return xv;
}

#ifdef NDS_AUTOTEST
/* What a run took and a program on a PC leaves to its end. On the calculator nothing else frees it. */
void headless_free(void)
{
    while (xheld) { char *before = *(char **) (void *) xheld; free(xheld); xheld = before; }
    free(xv); xv = NULL;
    free(ranges); ranges = NULL;
    free(dump_frames); dump_frames = NULL;
    free(tf_each); tf_each = NULL;
    nranges = capranges = 0;
    ndump = capdump = 0;
}
uint32_t headless_switches(uint8_t *store, int save)
{
    extern int nds_viewmatch __attribute__((weak));
    extern int nds_snd_hle __attribute__((weak)), nds_snd_hle_forget __attribute__((weak));
    extern uint32_t nds_snd_hle_failat __attribute__((weak));
    uint32_t at = 0;
#define SW(x) do { void *p_ = (void *) &(x); __asm__ ("" : "+r" (p_)); /* (weak: may be no address at all) */ \
        if (p_) { if (store && save) memcpy(store + at, p_, sizeof (x)); else if (store) memcpy(p_, store + at, sizeof (x)); \
                  at += sizeof (x); } } while (0)
    SW(g2d_turn8_on); SW(nds_g2d_again); SW(nds_g2d_fast); SW(nds_out565); SW(nds_gx_fast); SW(nds_geom_lazy);
    SW(nds_geom_direct); SW(nds_gxq); SW(nds_geom_skim); SW(nds_geom_ws); SW(nds_geom_skim_pays); SW(nds_geom_skim_diff);
    SW(nds_memo); SW(nds_memo_x); SW(nds_memo_full); SW(nds_memo_cut); SW(nds_vram_fast); SW(nds_spu_batch);
    SW(nds_spu_batch_hle); SW(nds_ev_probe); SW(nds_spu_events); SW(nds_spu_defer); SW(nds_spu_silent); SW(nds_arm7_fast);
    SW(nds_snd_hle); SW(nds_snd_hle_forget); SW(nds_snd_hle_failat); SW(nds_dma_now); SW(nds_geomfold); SW(nds_geomlogs); SW(nds_geomarm);
    SW(nds_dlreclaim); SW(nds_dlquads); SW(nds_dlretry); SW(nds_dlcache); SW(nds_dlcull); SW(nds_gx32); SW(nds_dlcoal);
    SW(nds_dlwatch); SW(nds_viewmatch); SW(nds_r3d_emit); SW(nds_loose); SW(nds_r3d_mode); SW(nds_r3d_watch); SW(r3df_walk2); SW(r3df_direct);
    SW(r3df_scan_palette); SW(r3df_scan_stream); SW(r3df_scan_cuts); SW(r3df_cuts);
#ifdef NDS_CPU_BLOCK
    SW(nds_cpu_block); SW(nds_lockstep); SW(nds_cpu_slices); SW(nds_cpu_quantum); SW(nds_cpu_cache_blocks);
    SW(nds_cpu_litfold); SW(nds_mem_log); SW(nds_sram); SW(nds_sram_plan); SW(nds_sram_avoid); SW(nds_sram_data); SW(nds_core_pad);
    SW(nds_sram_l3);
    SW(nds_core_stack); SW(nds_r3d_rows); SW(nds_cpu_jit); SW(nds_jit_arena_kb); SW(nds_jit_lookaside); SW(nds_jit_la0);
    SW(nds_jit_la2); SW(nds_jit_link); SW(nds_jit_max_recs); SW(nds_jit_native); SW(nds_jit_lockstep); SW(nds_jit_drv);
    SW(nds_jit_x); SW(nds_jit_sdk); SW(nds_jit_swi7); SW(nds_jit_cut); SW(nds_jit_memreg); SW(nds_jit_fmt); SW(nds_jit_io7);
    SW(nds_jit_zone_pages); SW(nds_jit_zone_model); SW(nds_jit_heat_lines); SW(nds_jit_heat_visit); SW(nds_jit_lend);
    SW(nds_jit_heat_top); SW(nds_jit_heat_first); SW(nds_jit_heat_maxgap); SW(nds_jit_heat_always); SW(nds_cpu_slice_dbg);
    SW(nds_cpu_slice_lo); SW(nds_cpu_slice_hi);
#endif
#undef SW
    return at;
}

/* The core goes on without its display-list cache (443 KB) or the geometry skip's recordings when the heap has no room for
 * them, slower and with the same pictures: a timed job says so (cache=N gives room). The first counts over all runs. */
static const char *memory_missing(uint32_t nomem0)
{
    geom_stats_t g = { 0 };
    if (noods_geom_stats) noods_geom_stats(&g);
    if (&nds_dl_nomem && nds_dl_nomem != nomem0) return "no_memory_dlcache";
    return g.record_fail ? "no_memory_geomskip" : NULL;
}

/* sram=1|2 asked for and not there: NULL, or why. Without it a job runs slower and says nothing. */
static const char *sram_missing(void)
{
    if (!&nds_sram || !sram_active || !sram_state || (nds_sram != 1 && nds_sram != 2 && nds_sram != 5)) return NULL;
    if (!sram_active()) return "sram_off";
    if (nds_sram == 5 && strstr(sram_state(), "level 3 refused")) return "sram_level3_refused";
    if (nds_sram != 1 && strstr(sram_state(), "level 2 refused")) return "sram_level2_refused";
    if (nds_sram == 5 && !strstr(sram_state(), "(level 3)")) return "sram_no_level3";   /* (a build without it: SRAM_L3) */
    return nds_sram != 1 && strstr(sram_state(), "left out") ? "sram_level2_partial" : NULL;   /* (a region's megabyte) */
}
#endif

int main(int argc, char **argv)
{
#ifdef NDS_AUTOTEST
    prof_start(NULL, 0, PB_CPU);   /* (a timed job before this one leaves the buckets on) */
    headless_timing = 0;
    const char *bad = NULL;        /* why the job cannot stand although it ran */
#endif
#ifdef NDS_AUTOTEST
    if (argc > 1 && !strcmp(strrchr(argv[1], '/') ? strrchr(argv[1], '/') + 1 : argv[1], "memprobe")) {
        timing_frame_mark(0);   /* (the model counts from the first mark) */
        return autotest_probe();
    }
    /* "jitselftest N": the program's start-up self-test of the JIT's cache maintenance (jit.c jit_selftest_mask), N times.
     * The core must not be open: a job of its own */
    if (argc > 2 && !strcmp(strrchr(argv[1], '/') ? strrchr(argv[1], '/') + 1 : argv[1], "jitselftest")) {
        uint32_t mask = 0;
        char *end = NULL;
        errno = 0;
        long v = strtol(argv[2], &end, 10);
        int n = (errno == 0 && end && end != argv[2] && *end == '\0' && v >= 1 && v <= INT_MAX) ? (int) v : 0;
        for (int i = 0; i < n; i++) {
            if (headless_frame_hook) headless_frame_hook((uint32_t) i);
            mask |= nds_jit_selftest_mask();
        }
        printf("jitselftest runs=%d mask=%08x\n", n, (unsigned) mask);
        return mask || n < 1 ? 5 : 0;
    }
#endif
    if (argc < 3) {
        fprintf(stderr, "usage: %s ROM FRAMES [args=FILE] [keys=SPEC] [dump=N+N] [out=PREFIX] [quiet=1] [hash=all] "
                        "[measure=N] [savestate=N:FILE] [loadstate=FILE] [rom=stream cache=2M] [audio=1] [wav=FILE]\n", argv[0]);
        return 2;
    }
    int n;
    char **v = expand_args(argc, argv, &n);
    if (!v || n < 3) return 2;
    const char *rom = v[1], *loadstate = NULL;
    uint32_t frames = (uint32_t) strtoul(v[2], NULL, 10);
    nds_options_t opt = { FE_API_VERSION, 0, 0, 0 };
    for (int i = 3; i < n; i++) {
        const char *a = v[i];
        if (!strncmp(a, "keys=", 5)) { if (!parse_keys(a + 5)) { fprintf(stderr, "bad %s\n", a); return 2; } }
        else if (!strncmp(a, "dump=", 5)) { if (!parse_dump(a + 5)) { fprintf(stderr, "bad %s\n", a); return 2; } }
        else if (!strncmp(a, "out=", 4)) out_prefix = a + 4;
        else if (!strncmp(a, "quiet=", 6)) quiet = atoi(a + 6);
        else if (!strcmp(a, "hash=all")) hash_all = 1;
        else if (!strcmp(a, "hash=565")) hash_all = hash_565 = 1;
        else if (!strncmp(a, "strips=", 7)) strips_on = atoi(a + 7);
        else if (!strncmp(a, "turn=", 5)) turn_on = atoi(a + 5);
        else if (!strncmp(a, "turn8=", 6)) { if (&g2d_turn8_on) g2d_turn8_on = atoi(a + 6); }   /* raster-census: 1 = the 8-line turn (src/video/g2d.h) */
        else if (!strncmp(a, "d3again=", 8)) { if (&nds_g2d_again) nds_g2d_again = atoi(a + 8); }
        else if (!strncmp(a, "g2dfast=", 8)) { if (&nds_g2d_fast) nds_g2d_fast = atoi(a + 8); }
#ifdef NDS_PRESENT_MODEL
        else if (!strcmp(a, "lcd=device")) device_present = 1;
        else if (!strcmp(a, "render=auto")) device_auto = 1;
        else if (!strcmp(a, "devicehz=396")) { device_mhz = 396; device_clock_set = 1; }
        else if (!strcmp(a, "devicehz=432")) { device_mhz = 432; device_clock_set = 1; }
        else if (!strcmp(a, "present=1")) present_on = 1;
        else if (!strcmp(a, "present=0")) present_on = 0;
        else if (!strcmp(a, "profclock=1")) prof_model_on = 1;   /* detailed, as in the speed test */
        else if (!strcmp(a, "profclock=2")) prof_model_on = 2;   /* as during gameplay */
        else if (!strcmp(a, "profclock=0")) prof_model_on = 3;   /* logger-off: the default game logger (no buckets) */
#else
        else if (!strncmp(a, "present=", 8)) present_on = atoi(a + 8);
#endif
#ifdef NDS_AUTOTEST
        else if (!strcmp(a, "profclock=0") || !strcmp(a, "profclock=1") || !strcmp(a, "profclock=2")) timed = a[10] - '0';
        else if (!strcmp(a, "profframes=1")) tf_lines = 1;
        else if (!strncmp(a, "romtrace=", 9)) {   /* every read of the ROM, "frame offset length" (tools/calib/slice.py) */
            extern FILE *romsrc_trace_file;
            if (!(romsrc_trace_file = fopen(a + 9, "w"))) { fprintf(stderr, "cannot write %s\n", a + 9); return 2; }
        }
#endif
        else if (!strncmp(a, "measure=", 8)) measure_from = (uint32_t) strtoul(a + 8, NULL, 10);
        else if (!strncmp(a, "savestate=", 10)) {
            const char *c = strchr(a + 10, ':');
            if (!c || !c[1] || nsaves == 16) { fprintf(stderr, "bad %s (savestate=N:FILE)\n", a); return 2; }
            saves[nsaves].frame = (uint32_t) strtoul(a + 10, NULL, 10);
            saves[nsaves++].path = c + 1;
        }
        else if (!strncmp(a, "loadstate=", 10)) loadstate = a + 10;
        else if (!strncmp(a, "audio=", 6)) audio_on = atoi(a + 6) != 0;   /* (the last one wins) */
        else if (!strncmp(a, "wav=", 4)) { wav_path = a + 4; audio_on = 1; }
        else if (!strcmp(a, "rom=stream")) opt.flags |= NDS_OPT_ROM_STREAM;
        else if (!strcmp(a, "rom=ram")) opt.flags &= ~(uint32_t) NDS_OPT_ROM_STREAM;
#ifdef NDS_CPU_BLOCK
        else if (!strncmp(a, "cpu=", 4)) nds_cpu_block = !strcmp(a + 4, "block");
        else if (!strncmp(a, "lockstep=", 9)) nds_lockstep = atoi(a + 9);
        else if (!strncmp(a, "slices=", 7)) nds_cpu_slices = atoi(a + 7);
        else if (!strncmp(a, "quantum=", 8)) nds_cpu_quantum = (uint32_t) strtoul(a + 8, 0, 0);
        else if (!strncmp(a, "cacheblocks=", 12)) nds_cpu_cache_blocks = (uint32_t) strtoul(a + 12, 0, 0);
        else if (!strncmp(a, "litfold=", 8)) nds_cpu_litfold = atoi(a + 8);   /* cpu4: 0 = no literal folding in slice mode */
        else if (!strncmp(a, "cpustats=", 9)) nds_cpu_stats_path = a + 9;
        else if (!strncmp(a, "memlog=", 7) && &nds_mem_log) nds_mem_log = atoi(a + 7);   /* M7 sram1: "mem:" lines */
        else if (!strncmp(a, "sram=", 5) && &nds_sram) nds_sram = atoi(a + 5);   /* M7: the on-chip SRAM (level) */
        else if (!strncmp(a, "sraml3=", 7) && &nds_sram_l3) nds_sram_l3 = (uint32_t) strtoul(a + 7, 0, 0);
        else if (!strncmp(a, "sramplan=", 9) && &nds_sram_plan) nds_sram_plan = (uint32_t) strtoul(a + 9, 0, 0);
        else if (!strncmp(a, "sramavoid=", 10) && &nds_sram_avoid) nds_sram_avoid = (uint32_t) strtoul(a + 10, 0, 0);
        else if (!strncmp(a, "sramdata=", 9) && &nds_sram_data) nds_sram_data = (uint32_t) strtoul(a + 9, 0, 0);
        else if (!strncmp(a, "corepad=", 8) && &nds_core_pad) nds_core_pad = (uint32_t) strtoul(a + 8, 0, 0);
        else if (!strncmp(a, "csmark=", 7)) cs_mark = (uint32_t) strtoul(a + 7, 0, 0);
        else if (!strncmp(a, "corestack=", 10)) nds_core_stack = atoi(a + 10);   /* integ/r7 (core_stack.h) */
        else if (!strncmp(a, "r3drows=", 8) && &nds_r3d_rows) nds_r3d_rows = atoi(a + 8);
        /* M4 JIT (src/core/jit/jit.h): jit=1 needs slices=1 */
        else if (!strncmp(a, "jit=", 4)) nds_cpu_jit = atoi(a + 4);
        else if (!strncmp(a, "jitarena=", 9)) nds_jit_arena_kb = (uint32_t) strtoul(a + 9, 0, 0);
        else if (!strncmp(a, "jitla=", 6)) nds_jit_lookaside = atoi(a + 6);
        else if (!strncmp(a, "jitla0=", 7)) nds_jit_la0 = atoi(a + 7);
        else if (!strncmp(a, "jitla2=", 7)) nds_jit_la2 = atoi(a + 7);   /* cpu-stubs P4: the second-level lookaside */
        else if (!strncmp(a, "jitlink=", 8)) nds_jit_link = atoi(a + 8);
        else if (!strncmp(a, "jitmax=", 7)) nds_jit_max_recs = (uint32_t) strtoul(a + 7, 0, 0);
        else if (!strncmp(a, "jitnative=", 10)) nds_jit_native = (int) strtol(a + 10, 0, 0);
        else if (!strncmp(a, "jitlock=", 8)) nds_jit_lockstep = atoi(a + 8);
        else if (!strncmp(a, "jitdrv=", 7)) nds_jit_drv = atoi(a + 7);   /* stage 2: 0 = the slice loops in C */
        else if (!strncmp(a, "jitx=", 5)) nds_jit_x = (int) strtol(a + 5, 0, 0);   /* stage 3: JX3_* paths */
        else if (!strncmp(a, "sdkleaf=", 8)) nds_jit_sdk = (int) strtol(a + 8, 0, 0);   /* sdk-leaf: JSDK_* (0 = off) */
        else if (!strncmp(a, "jitswi7=", 8)) nds_jit_swi7 = atoi(a + 8);   /* dec05 arm7: the table SWIs in line */
        else if (!strncmp(a, "jitcut=", 7)) nds_jit_cut = (int) strtol(a + 7, 0, 0);   /* dec06 cpucuts: JCUT_* */
        else if (!strncmp(a, "jitmemreg=", 10)) nds_jit_memreg = (int) strtol(a + 10, 0, 0);
        else if (!strncmp(a, "jitfmt=", 7)) nds_jit_fmt = (int) strtol(a + 7, 0, 0);   /* dec06 jitfmt: JF_* */
        else if (!strncmp(a, "jitio7=", 7)) nds_jit_io7 = (int) strtol(a + 7, 0, 0);   /* dec05 arm7-io: JIO7_* */
#ifdef JIT_IO7_BISECT
        else if (!strncmp(a, "jitio7skip=", 11)) {   /* dec05 arm7-io, the bisect build: up to 4 ARM7 addresses */
            const char *q = a + 11;
            for (int k = 0; k < 4 && *q; k++) { char *e; nds_jit_io7_skip[k] = (uint32_t) strtoul(q, &e, 0); q = *e == ',' ? e + 1 : e; }
        }
#endif
        else if (!strncmp(a, "jitmap=", 7)) nds_jit_map_path = a + 7;   /* stage 6: the arenas' blocks at detach */
        else if (!strncmp(a, "jitzone=", 8)) {   /* stage 6: pages for the stubs and the hot zone, ARM9[,ARM7] */
            char *e; nds_jit_zone_pages[0] = (uint32_t) strtoul(a + 8, &e, 0);
            if (*e == ',') nds_jit_zone_pages[1] = (uint32_t) strtoul(e + 1, 0, 0);
        }
        else if (!strncmp(a, "jitzonefast=", 12)) nds_jit_zone_model = atoi(a + 12);
        else if (!strncmp(a, "jitheatlines=", 13)) nds_jit_heat_lines = (uint32_t) strtoul(a + 13, 0, 0);
        else if (!strncmp(a, "jitheatvisit=", 13)) nds_jit_heat_visit = (uint32_t) strtoul(a + 13, 0, 0);   /* cpu-census (integ/r6: default 16; 0 = every entry) */
        else if (!strncmp(a, "jitlend=", 8)) nds_jit_lend = atoi(a + 8);   /* zone14: 0 = the ARM7 zone never lent */
        else if (!strncmp(a, "jitheattop=", 11)) nds_jit_heat_top = (uint32_t) strtoul(a + 11, 0, 0);   /* zone14 */
        else if (!strncmp(a, "jitheat=", 8)) {   /* stage 6: FIRST[,MAXGAP] frames */
            char *e; nds_jit_heat_first = (uint32_t) strtoul(a + 8, &e, 0);
            if (*e == ',') nds_jit_heat_maxgap = (uint32_t) strtoul(e + 1, &e, 0);
            if (*e == ',') nds_jit_heat_always = atoi(e + 1);
        }
        else if (!strncmp(a, "evlog=", 6)) nds_cpu_evlog_path = a + 6;
        else if (!strncmp(a, "slicedbg=", 9)) nds_cpu_slice_dbg = (uint32_t) strtoul(a + 9, 0, 0);
        else if (!strncmp(a, "slicelo=", 8)) nds_cpu_slice_lo = (uint32_t) strtoul(a + 8, 0, 0);
        else if (!strncmp(a, "slicehi=", 8)) nds_cpu_slice_hi = (uint32_t) strtoul(a + 8, 0, 0);
#else
        else if (!strcmp(a, "cpu=noods")) { }
#endif
        else if (!strncmp(a, "cache=", 6)) {
            char *end;
            unsigned long k = strtoul(a + 6, &end, 10);
            opt.rom_cache_kb = (uint32_t) (*end == 'M' || *end == 'm' ? k * 1024 : k);
        }
        else if (!strcmp(a, "shown=top")) nds_core_set_shown(NDS_SHOW_TOP);
        else if (!strcmp(a, "shown=bottom")) nds_core_set_shown(NDS_SHOW_BOTTOM);
        else if (!strcmp(a, "shown=both")) nds_core_set_shown(NDS_SHOW_BOTH);
        else if (!strncmp(a, "render=", 7) && atoi(a + 7) >= 1) render_n = (uint32_t) atoi(a + 7);
        else if (!strncmp(a, "out565=", 7) && &nds_out565) nds_out565 = atoi(a + 7);
        else if (!strncmp(a, "stateold=", 9) && &nds_state_old) nds_state_old = atoi(a + 9);
        else if (!strncmp(a, "gxfast=", 7) && &nds_gx_fast) nds_gx_fast = atoi(a + 7);
        else if (!strncmp(a, "geomlazy=", 9) && &nds_geom_lazy) nds_geom_lazy = atoi(a + 9);
        else if (!strncmp(a, "geomdirect=", 11) && &nds_geom_direct) nds_geom_direct = atoi(a + 11);
        else if (!strncmp(a, "gxq=", 4) && &nds_gxq) nds_gxq = atoi(a + 4);
        else if (!strncmp(a, "geomskim=", 9) && &nds_geom_skim) { nds_geom_skim = atoi(a + 9); geom_skim_report = 1; }
        else if (!strncmp(a, "geomws=", 7) && &nds_geom_ws) nds_geom_ws = atoi(a + 7);
        else if (!strncmp(a, "geomarm=", 8) && &nds_geomarm) nds_geomarm = atoi(a + 8);
        else if (!strncmp(a, "geomskimpays=", 13) && &nds_geom_skim_pays) nds_geom_skim_pays = atoi(a + 13);
        else if (!strncmp(a, "geomskimdiff=", 13) && &nds_geom_skim_diff) nds_geom_skim_diff = atoi(a + 13);
        else if (!strncmp(a, "memo=", 5) && &nds_memo) nds_memo = atoi(a + 5);
        else if (!strncmp(a, "memox=", 6) && &nds_memo_x) nds_memo_x = atoi(a + 6);
        else if (!strncmp(a, "memofull=", 9) && &nds_memo_full) nds_memo_full = (uint32_t) atoi(a + 9);
        else if (!strncmp(a, "memocut=", 8) && &nds_memo_cut) nds_memo_cut = (uint32_t) atoi(a + 8);
        else if (!strncmp(a, "geomskip=", 9)) geom_skip = atoi(a + 9);
        else if (!strncmp(a, "vramfast=", 9) && &nds_vram_fast) nds_vram_fast = atoi(a + 9) != 0;
        else if (!strncmp(a, "spubatch=", 9) && &nds_spu_batch) nds_spu_batch = (uint32_t) atoi(a + 9);
        else if (!strncmp(a, "spubatchhle=", 12) && &nds_spu_batch_hle) nds_spu_batch_hle = (uint32_t) atoi(a + 12);
        else if (!strncmp(a, "evprobe=", 8) && &nds_ev_probe) nds_ev_probe = atoi(a + 8);
        else if (!strncmp(a, "spuev=", 6) && &nds_spu_events) nds_spu_events = (uint32_t) atoi(a + 6);
        else if (!strncmp(a, "spudefer=", 9) && &nds_spu_defer) nds_spu_defer = (uint32_t) atoi(a + 9);
        else if (!strncmp(a, "spusilent=", 10)) {   /* 1: FE_API 7's NDS_OPT_SPU_SILENT; 2: spu.cpp's mode 2 */
            spu_silent = atoi(a + 10);
            if (spu_silent >= 2 && &nds_spu_silent) nds_spu_silent = (uint32_t) spu_silent;
        }
        else if (!strncmp(a, "arm7fast=", 9) && &nds_arm7_fast) { nds_arm7_fast = (int) strtol(a + 9, 0, 0); arm7fast_given = 1; }
        else if (nds_snd_hle_cli && nds_snd_hle_cli(a)) {}
        else if (!strncmp(a, "spumix=", 7)) spu_mix_at = (uint32_t) atoi(a + 7);
        else if (!strncmp(a, "spumute=", 8)) spu_mute_at = (uint32_t) atoi(a + 8);
        else if (!strncmp(a, "dmanow=", 7) && &nds_dma_now) nds_dma_now = atoi(a + 7);
        else if (!strncmp(a, "geomfold=", 9)) { if (&nds_geomfold) nds_geomfold = atoi(a + 9); }
        else if (!strncmp(a, "geomlogs=", 9)) { if (&nds_geomlogs) nds_geomlogs = atoi(a + 9); }
        else if (!strncmp(a, "dlreclaim=", 10)) { if (&nds_dlreclaim) nds_dlreclaim = atoi(a + 10); }
        else if (!strncmp(a, "dlquads=", 8)) { if (&nds_dlquads) nds_dlquads = atoi(a + 8); }
        else if (!strncmp(a, "dlretry=", 8)) { if (&nds_dlretry) nds_dlretry = atoi(a + 8); }
        else if (!strncmp(a, "dlcache=", 8)) { if (&nds_dlcache) nds_dlcache = atoi(a + 8); }
        else if (!strncmp(a, "dlcull=", 7)) { if (&nds_dlcull) nds_dlcull = atoi(a + 7); }
        else if (!strncmp(a, "gx32=", 5)) { if (&nds_gx32) nds_gx32 = atoi(a + 5); }
        else if (!strncmp(a, "dlcoal=", 7)) { if (&nds_dlcoal) nds_dlcoal = atoi(a + 7); }
        else if (!strncmp(a, "dlwatch=", 8)) { if (&nds_dlwatch) nds_dlwatch = atoi(a + 8); }
        else if (!strncmp(a, "r3demit=", 8)) { if (&nds_r3d_emit) nds_r3d_emit = atoi(a + 8); }   /* EXP-0113 (W1.3): the raster writes the 3D picture into the turn target */
        else if (!strncmp(a, "viewmatch=", 10)) { extern int nds_viewmatch __attribute__((weak)); if (&nds_viewmatch) nds_viewmatch = atoi(a + 10); }   /* EXP-0112: a view found by its finished polygons */
        else if (!strncmp(a, "loose=", 6) && &nds_loose) nds_loose = atoi(a + 6);
        else if (!strncmp(a, "r3d=", 4) && &nds_r3d_mode) {
            if (!strcmp(a + 4, "exact")) nds_r3d_mode = 0;
            else if (!strcmp(a + 4, "fast")) nds_r3d_mode = 1;
            else if (!strcmp(a + 4, "oracle")) nds_r3d_mode = 2;
            else { fprintf(stderr, "bad %s (r3d=exact|fast|oracle)\n", a); return 2; }
        }
        else if (!strcmp(a, "r3dstats=1")) r3d_stats_on = 1;
        else if (!strncmp(a, "r3dwalk2=", 9)) { if (&r3df_walk2) r3df_walk2 = atoi(a + 9); }
        else if (!strncmp(a, "r3ddirect=", 10)) { if (&r3df_direct) r3df_direct = atoi(a + 10); }
        else if (!strncmp(a, "scanpalette=", 12)) { if (&r3df_scan_palette) r3df_scan_palette = atoi(a + 12); }
        else if (!strncmp(a, "scanstream=", 11)) { if (&r3df_scan_stream) r3df_scan_stream = atoi(a + 11); }
        else if (!strncmp(a, "scancuts=", 9)) { if (&r3df_scan_cuts) r3df_scan_cuts = atoi(a + 9); }
        else if (!strncmp(a, "r3dcuts=", 8)) { if (&r3df_cuts) r3df_cuts = (int)strtol(a + 8, 0, 0); }
        else if (!strcmp(a, "r3dwatch=1")) { r3d_stats_on = 1; if (&nds_r3d_watch) nds_r3d_watch = 1; }
        else if (!strcmp(a, "layer3d=1")) layer3d_on = 1;
        else { fprintf(stderr, "unknown argument %s\n", a); return 2; }
    }
    /* The census reports counts for the ordinary packed raster kernels,
     * including touched rows and the old ARM dispatch classes. */
    if (r3d_stats_on && &r3df_scan_palette) r3df_scan_palette = 0;
#ifdef NDS_PRESENT_MODEL
    if (!device_present && (device_auto || device_clock_set)) {
        fprintf(stderr, "render=auto and devicehz require lcd=device\n");
        return 2;
    }
    if (device_present) {
        int top = 0, rgb565 = 0, render_args = 0;
        for (int i = 3; i < n; i++) {
            if (!strncmp(v[i], "out565=", 7)) rgb565 = !strcmp(v[i], "out565=1");
            if (!strncmp(v[i], "shown=", 6)) top = !strcmp(v[i], "shown=top");
            if (!strncmp(v[i], "render=", 7)) {
                if (++render_args > 1) { fprintf(stderr, "duplicate LCD draw policy\n"); return 2; }
                if (!strcmp(v[i], "render=auto")) continue;
                char *end;
                unsigned long value = strtoul(v[i] + 7, &end, 10);
                if (!v[i][7] || *end || value < 1 || value > 10) {
                    fprintf(stderr, "LCD draw policy must be auto or 1..10\n"); return 2;
                }
            }
        }
        if (wav_path || (audio_on && spu_silent)) {
            fprintf(stderr, "lcd=device audio requires audio=1, spusilent=0 and no WAV output\n");
            return 2;
        }
        if (!top || !rgb565 || !&nds_out565 || nds_out565 != 1 || frames < 2 || measure_from >= frames - 1 ||
            present_on || nsaves || ndump || strips_on || hash_all) {
            fprintf(stderr, "lcd=device needs top-only RGB565 and two marked frames; use separate runs for dumps, hashes or saves\n");
            return 2;
        }
        present_model_init(device_mhz, device_auto ? 0 : render_n);
    }
#endif
    /* spu3: spusilent=N keeps the core silent with audio=1 / wav= too (the tools that always pass audio=1 then compare
     * silent runs): no NDS_OPT_AUDIO, no ring, the PCM hash over nothing */
    if (audio_on && !spu_silent) opt.flags |= NDS_OPT_AUDIO;
    if (spu_silent) opt.flags |= NDS_OPT_SPU_SILENT;
#ifdef NDS_CALIB_FIXTURE
    if (calib_rom_open(rom, &opt)) { fprintf(stderr, "cannot open NDZ fixture %s\n", rom); return 3; }
#elif defined(NDS_AUTOTEST)
    if (timed >= 0) {
        if (measure_from >= frames - 1 || hash_all) { fprintf(stderr, "profclock needs measure=N, two frames after it and no hash=\n"); return 2; }
        if (tf_lines && timed) {
            uint32_t most = frames - measure_from;
            tf_each = malloc((most < TF_MOST ? most : TF_MOST) * sizeof *tf_each);
            if (!tf_each) { fprintf(stderr, "no memory for profframes=1\n"); return 3; }
        }
        if (!autotest_clock_begin()) { printf("status no_clock\n"); return 4; }
        if (timed) {
            prof_start(autotest_clock, 0, PB_CPU);   /* before the open: new_core wraps the tasks */
            prof_set_detail(timed == 1);
        }
    }
    if (autotest_rom_open(rom, opt.rom_cache_kb)) { fprintf(stderr, "cannot open ROM %s\n", rom); return 3; }
#else
    if (rom_flat_open(rom)) { fprintf(stderr, "cannot open ROM %s\n", rom); return 3; }
#endif
#ifdef NDS_PRESENT_MODEL
    if (prof_model_on && !device_present) { fprintf(stderr, "profclock needs lcd=device\n"); return 2; }
    if (prof_model_on == 3) printf("model logger=off profclock=0\n");   /* (prof_clock stays NULL: nothing wrapped) */
    else if (prof_model_on) {
        prof_start(prof_model_clock, 0, PB_CPU);   /* before the open: new_core wraps the tasks */
        prof_set_detail(prof_model_on == 1);
        printf("model logger=%s profclock=%d\n", prof_model_on == 1 ? "detailed" : "gameplay", prof_model_on);
    }
#endif
    if (strips_on) nds_core_set_strips(fe_strip_sink);   /* draw5 (FE_API 8) */
    if (nds_core_open(&opt)) {
        fprintf(stderr, "core open failed\n");
#ifdef NDS_AUTOTEST
        /* (its largest block is the Core's, 9.2 MB: the OS's heap in pieces after many jobs has room, but not in one) */
        uint32_t kb = 16384;
        for (void *p; kb; kb -= 64) if ((p = malloc(kb << 10))) { free(p); break; }
        printf("status core_open_failed the largest free block is %lu KB beside the ROM cache\n", (unsigned long) kb);
#endif
        return 3;
    }
    if (loadstate && nds_core_state_load(loadstate)) { fprintf(stderr, "cannot load state %s\n", loadstate); return 3; }
#ifdef NDS_PRESENT_MODEL
    if (device_present) {   /* the frontend's own turn (app.c turn_next); turn=0 turns it off */
        if (&app_opt_turn) app_opt_turn = turn_on != 0;
        turn_on = 0;
    }
#endif
    if (turn_on < 0) turn_on = 0;
    if (turn_on && (!&nds_out565 || nds_out565 != 1 || strips_on)) {
        fprintf(stderr, "turn=1 needs out565=1 and no strips\n");
        return 2;
    }
    if (turn_on) turn_set();
    if (wav_path) {
        wav_file = fopen(wav_path, "wb");
        if (!wav_file) { fprintf(stderr, "cannot write %s\n", wav_path); return 3; }
        wav_header(wav_file, 0);
    }
    latch_input(nds_core_frame_count()); /* the first frame after a start or a loadstate gets its keys too */
#ifdef NDS_PRESENT_MODEL
    if (device_auto) present_model_latch_auto(geom_skip);
    else
#endif
    {
        if (render_n > 1) nds_core_set_render(nds_core_frame_count() % render_n == 0);
        if (geom_skip) nds_core_set_render_ahead(ahead_mask(nds_core_frame_count() + 1));
    }
#ifdef NDS_CALIB_FIXTURE
    romsrc_playing(1);
#endif
#ifdef NDS_AUTOTEST
    bad = sram_missing();
    uint32_t nomem0 = &nds_dl_nomem ? nds_dl_nomem : 0;
#endif
    uint32_t done = nds_core_run(frames);
#ifdef NDS_AUTOTEST
    if (!bad) bad = sram_missing();
    if (&nds_sram && nds_sram && sram_state) printf("note %s\n", sram_state());
    if (timed >= 0) {
        const char *why = autotest_clock_end();
        if (!bad) bad = memory_missing(nomem0);
        if (why) bad = why;
        timed_print();
        prof_start(NULL, 0, PB_CPU);
        headless_timing = 0;
        free(tf_each);
        tf_each = NULL;
    }
    if (bad) printf("status %s\n", bad);
#endif
#ifdef NDS_CALIB_FIXTURE
    romsrc_playing(0);
    romsrc_drive_stats io;
    romsrc_drive_stats_get(&io);
    if (io.failed) { fprintf(stderr, "NDZ fixture read failed\n"); return 3; }
#endif
#ifdef NDS_PRESENT_MODEL
    if (device_present) {
        present_model_report();
        if (audio_on) printf("model audio frames=%u\n", (unsigned) model_audio_frames);
    }
    if (prof_model_on) prof_model_print();
#endif
    printf("done frames=%u top=%08x bottom=%08x all=%08x", (unsigned) done, (unsigned) last_top,
           (unsigned) last_bot, (unsigned) all_hash);
#ifdef NDS_PRESENT_MODEL
    if (!device_present)
#endif
        if (audio_on) printf(" audio=%08x frames=%u", (unsigned) audio_hash, (unsigned) audio_frames);
    printf("\n");
    if (wav_file) {
        fseek(wav_file, 0, SEEK_SET);
        wav_header(wav_file, audio_frames * 4);
        fclose(wav_file);
    }
    if (noods_video_stats) {
        video_stats_t vs;
        noods_video_stats(&vs);
        printf("video frames=%u capture_frames=%u capture_lines=%u late3d=%u lines2d=%u/%u lines3d=%u partial=%u\n",
               (unsigned) vs.frames, (unsigned) vs.capture_frames, (unsigned) vs.capture_lines,
               (unsigned) vs.late_3d_lines, (unsigned) vs.lines_2d[0], (unsigned) vs.lines_2d[1],
               (unsigned) vs.lines_3d, (unsigned) vs.partial);
    }
    if (nds_snd_hle_report) nds_snd_hle_report();
    if (arm7fast_given && nds_arm7_fast_stats)
        printf("arm7fast engaged=%u handoffs=%u lists=%u forwarded=%u watchdog=%u unknown=%u overwritten=%u\n",
               (unsigned) nds_arm7_fast_stats[0], (unsigned) nds_arm7_fast_stats[1], (unsigned) nds_arm7_fast_stats[2],
               (unsigned) nds_arm7_fast_stats[3], (unsigned) nds_arm7_fast_stats[4], (unsigned) nds_arm7_fast_stats[5],
               (unsigned) nds_arm7_fast_stats[6]);
    if (&nds_out565 && nds_out565 && noods_draw_stats) {
        uint32_t d[2];
        noods_draw_stats(d);
        printf("draw5 strips=%u swapped=%u sink_calls=%u strip_frames=%u\n", (unsigned) d[0], (unsigned) d[1],
               (unsigned) strip_calls, (unsigned) strip_frames);
        if (turn_on) printf("turn turned=%u same=%u rgb565=%u\n", (unsigned) turn_count[2], (unsigned) turn_count[1],
                            (unsigned) turn_count[0]);
        if (nds_core_d3_again) printf("d3again lines=%u\n", (unsigned) nds_core_d3_again());
        if (&nds_r3d_emit && nds_r3d_emit && &r3df_lcd) printf("r3demit pictures=%u strips=%u\n", (unsigned) r3df_lcd.frames, (unsigned) r3df_lcd.strips);
    }
    if (geom_skip && noods_geom_stats) {
        geom_stats_t g;
        noods_geom_stats(&g);
        {
            extern uint32_t nds_dl_opens __attribute__((weak)), nds_dl_extends __attribute__((weak)),
                            nds_dl_culled __attribute__((weak)), nds_dl_cchunks __attribute__((weak));
            if (&nds_dl_opens && &nds_dl_extends && &nds_dl_culled && &nds_dl_cchunks)
                printf("dl opens=%u extends=%u culled=%u chunks=%u\n", nds_dl_opens, nds_dl_extends, nds_dl_culled, nds_dl_cchunks);
        }
        printf("geom swaps=%u skipped=%u replays=%u/%u replay_cmds=%u ramcount=%u/%u record_full=%u snapshots=%u record_fail=%u record_max=%u replayed=%u\n",
               (unsigned) g.swaps, (unsigned) g.skipped_swaps, (unsigned) g.replays_in, (unsigned) g.replays_out,
               (unsigned) g.replay_cmds, (unsigned) g.ramcount_reads, (unsigned) g.ramcount_replays,
               (unsigned) g.record_full, (unsigned) g.snapshots, (unsigned) g.record_fail, (unsigned) g.record_max,
               (unsigned) g.replays);
        printf("geom skip_tests=%u skip_mtx_reads=%u catch_ups=%u/%u compactions=%u compact_run=%u compact_full=%u stat_clears=%u\n",
               (unsigned) g.skip_tests, (unsigned) g.skip_mtx_reads, (unsigned) g.catch_ups, (unsigned) g.catch_up_ops,
               (unsigned) g.compactions, (unsigned) g.compact_run, (unsigned) g.compact_full, (unsigned) g.stat_clears);
    }
    if (geom_skim_report && nds_geom_skim_stats) {
        uint32_t k[8];
        nds_geom_skim_stats(k);
        printf("geomskim on=%d started=%u refused=%u polygons=%u vertices=%u by_vertex=%u by_other=%u "
               "executed_after=%u passed_over=%u\n", nds_geom_skim, (unsigned) k[0], (unsigned) k[1], (unsigned) k[2],
               (unsigned) k[3], (unsigned) k[4], (unsigned) k[5], (unsigned) k[6], (unsigned) k[7]);
    }
    if (r3d_stats_on && r3df_stats_print) r3df_stats_print();
    fflush(stdout);
    nds_core_close();
    if (&nds_sram && sram_active()) { sram_quit(); fprintf(stderr, "%s\n", sram_state()); }   /* M7: the program's quit */
#ifdef NDS_CALIB_FIXTURE
    romsrc_close();
#elif defined(NDS_AUTOTEST)
    autotest_rom_close();
#else
    rom_flat_close();
#endif
    (void) last_frame_no;
    return 0;
}
