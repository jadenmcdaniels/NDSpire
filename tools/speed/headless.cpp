/*
    Headless NooDS for speed measurements (branch speed-baseline).

    Loads a DS ROM with NooDS's HLE BIOS and direct boot (no BIOS or firmware
    files), runs it for a number of DS frames on one thread, with no audio
    output, no fps limit and no frameskip, and can dump frames to PPM files.
    The same file builds for the PC (g++) and for the TI-Nspire CX II's CPU
    (arm-none-eabi-g++, newlib, run under qemu-arm with semihosting): see
    speed/Makefile and speed/calc_speed.sh.

      headless ROM FRAMES [key=value ...]
        dump=N[+N...]   frames to write as OUT_fNNNN.ppm (256x384, top screen first)
        out=PREFIX      file prefix for dumps (default: headless)
        keys=SPEC       input: comma-separated FROM-TO:KEY[+KEY...], keys held
                        for frames FROM..TO inclusive; KEY is a b x y l r start
                        select up down left right, or touch/X/Y (screen coords);
                        FROM-TO:KEY[+KEY...]@P/L presses them for L frames every P
                        frames from FROM to TO. keys= may repeat (each adds)
        audio=0|1       NooDS's SPU mixing (Settings::emulateAudio, default 1)
        arm7hle=0|1     NooDS's HLE ARM7 (Settings::arm7Hle, default 0)
        base=DIR        NooDS base path (saves/states folders; default .)
        quiet=1         don't print a line per frame
        args=FILE       more arguments from FILE (white space between them): command lines
                        over about 255 bytes don't reach the program under semihosting;
                        an args file may hold args= too (a scene's input script)
        bracket=7|9     split builds: the CPU whose instructions are bracketed for the plugin
                        (default 7)
        measure=N       call timing_frame_mark only from frame N on (default 0): the
                        plugin counts nothing before the first mark, so boot frames
                        stay out of its per-address totals too
        savestate=N:FILE  after frame N, write a NooDS save state to FILE and FILE.txt
                        (the frame number and the cartridge's save memory size); may repeat
        loadstate=FILE  start from FILE (written by savestate=): the run goes on at frame
                        N+1 with the same frame numbers (keys=, dump=, measure=, FRAMES are
                        absolute). A state the PC build wrote loads in the ARM build: two
                        enum fields differ in size and are converted, into OUT.state (see
                        saveState below); speed/calc_speed.sh's state= checks the ARM
                        build's frames against a PC run from boot
        statelayout=FILE  at the end, write a state to FILE and print where its parts start

    timing_frame_mark(n) is called before each frame is run, and once more
    after the last frame's emulation: the ARM926 plugin's mark= splits the
    instruction counts per frame there. A dump (or the hash printed without
    quiet=1) runs inside the frame it follows, so measured runs dump only
    frames MEASURE-1 and FRAMES-1 (speed/calc_speed.sh), which aren't timed. A frame
    is one DS frame: runCore() is called until Gpu::getFrame() hands over a
    finished frame, as NooDS's frontends do.

    Arguments have no spaces: semihosting splits the command line at them.
*/

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <unistd.h>
#include <vector>

#include "core/core.h"

extern "C" __attribute__((noinline, used)) void timing_frame_mark(int frame) {
    asm volatile("" : : "r"(frame) : "memory");
}

// Guest instruction counters and one CPU's brackets (used by split builds only: speed/speed_hooks.h)
extern "C" {
uint32_t speed_ops[2];
bool speed_bracket_arm7 = true;
__attribute__((noinline, used)) void speed_cpu_begin(void) { asm volatile(""); }
__attribute__((noinline, used)) void speed_cpu_end(void) { asm volatile(""); }
}

// The DS's real-time clock reads the host's time (src/core/io/rtc.cpp:93-94);
// linked with --wrap=time --wrap=localtime it reads a fixed time instead, so
// runs on the PC and under qemu see the same date (games seed from it).
extern "C" time_t __wrap_time(time_t *t) {
    time_t fixed = 1767268800; // 2026-01-01 12:00:00 UTC
    if (t) *t = fixed;
    return fixed;
}
extern "C" struct tm *__wrap_localtime(const time_t *t) {
    return gmtime(t);
}

struct KeyRange {
    int from, to;
    int key; // NooDS key index, or -1 for touch
    int x, y;
};

static int keyIndex(const std::string &name) {
    static const char *names[] = { "a", "b", "select", "start", "right", "left", "up", "down", "r", "l", "x", "y" };
    for (int i = 0; i < 12; i++)
        if (name == names[i]) return i;
    return -2;
}

static bool parseKeys(const char *spec, std::vector<KeyRange> &out) {
    std::string s = spec;
    size_t pos = 0;
    while (pos < s.size()) {
        size_t end = s.find(',', pos);
        if (end == std::string::npos) end = s.size();
        std::string item = s.substr(pos, end - pos);
        pos = end + 1;
        int from, to;
        char rest[128];
        if (sscanf(item.c_str(), "%d-%d:%127s", &from, &to, rest) != 3) {
            if (sscanf(item.c_str(), "%d:%127s", &from, rest) != 2) return false;
            to = from;
        }
        // KEYS@P/L: pressed for L frames every P frames from FROM, up to TO (e.g. 100-300:a@40/5)
        std::string keys = rest;
        int period = 0, length = 0;
        size_t at = keys.find('@');
        if (at != std::string::npos) {
            if (sscanf(keys.c_str() + at + 1, "%d/%d", &period, &length) != 2 || period <= 0 || length <= 0)
                return false;
            keys = keys.substr(0, at);
        }
        size_t kp = 0;
        while (kp < keys.size()) {
            size_t ke = keys.find('+', kp);
            if (ke == std::string::npos) ke = keys.size();
            std::string k = keys.substr(kp, ke - kp);
            kp = ke + 1;
            KeyRange r = { from, to, 0, 0, 0 };
            if (k.compare(0, 6, "touch/") == 0) {
                r.key = -1;
                if (sscanf(k.c_str() + 6, "%d/%d", &r.x, &r.y) != 2) return false;
            }
            else if ((r.key = keyIndex(k)) < -1) {
                return false;
            }
            if (!period) {
                out.push_back(r);
                continue;
            }
            for (int f = from; f <= to; f += period) {
                r.from = f;
                r.to = std::min(f + length - 1, to);
                out.push_back(r);
            }
        }
    }
    return true;
}

// Save states. The state is NooDS's (SaveStates::saveState, src/core/save_states.cpp:80-121): the harness
// writes the same parts in the same order itself, to note where each starts, and loads it with NooDS's
// SaveStates::loadState. FILE.txt beside it holds "frame N savesize S enum E" and the parts' offsets:
//  * savesize: CartridgeNds::loadState reads the save memory into the buffer the cartridge already has
//    (src/core/memory/cartridge.cpp:185-186), and a core started without a save file has none (saveSize -1,
//    :57-79, cartridge.h:58), so the loader sizes it first.
//  * enum: NooDS writes two enum fields with sizeof: CartridgeNds::cmdMode (NdsCmdMode, cartridge.h:31,96) and
//    Gpu3D::state (GXState, gpu_3d.h:30, written first, gpu_3d.cpp:70). arm-none-eabi-gcc makes enums as small
//    as their values (AAPCS short enums: 1 byte here) and x86-64 gcc 4 bytes, so a state from the PC build is
//    6 bytes longer than the ARM build's and doesn't load there as is (the ARM build reads garbage from the
//    cartridge part on and aborts). The loader converts: it keeps the low byte(s) of those two fields
//    (little-endian on both, values 0-4) and drops or zero-pads the rest. Everything else NooDS writes has
//    the same size on both (checked with statelayout=: all other parts are the same length), including
//    SchedEvent {SchedTask; uint32_t}, which is 8 bytes on both.
static const char *const statePartNames[] = { "core", "aes", "cartridgeGba", "cartridgeNds", "cp15", "divSqrt",
    "dma0", "dma1", "gpu", "gpu2D0", "gpu2D1", "gpu3D", "gpu3DRenderer", "hleArm7", "hleBios0", "hleBios1",
    "hleBios2", "i2c", "interpreter0", "interpreter1", "ipc", "memory", "ndma0", "ndma1", "rtc", "sdMmc", "spi",
    "spu", "timers0", "timers1", "wifi", "end" };
static const int NUM_PARTS = sizeof(statePartNames) / sizeof(statePartNames[0]);

static bool writeStateParts(Core *core, FILE *file, long *offsets) {
    static const char tag[4] = { 'N', 'O', 'O', 'D' };
    uint32_t version = 10;   // SaveStates::stateVersion (src/core/save_states.cpp:23)
    fwrite(tag, 1, 4, file);
    fwrite(&version, 4, 1, file);
    int i = 0;
    offsets[i++] = ftell(file); core->saveState(file);
#define PART(x) do { offsets[i++] = ftell(file); core->x.saveState(file); } while (0)
    PART(aes); PART(cartridgeGba); PART(cartridgeNds); PART(cp15); PART(divSqrt); PART(dma[0]); PART(dma[1]);
    PART(gpu); PART(gpu2D[0]); PART(gpu2D[1]); PART(gpu3D); PART(gpu3DRenderer); PART(hleArm7); PART(hleBios[0]);
    PART(hleBios[1]); PART(hleBios[2]); PART(i2c); PART(interpreter[0]); PART(interpreter[1]); PART(ipc);
    PART(memory); PART(ndma[0]); PART(ndma[1]); PART(rtc); PART(sdMmc); PART(spi); PART(spu); PART(timers[0]);
    PART(timers[1]); PART(wifi);
#undef PART
    offsets[i++] = ftell(file);
    return i == NUM_PARTS && !ferror(file);
}

static bool saveState(Core *core, const std::string &path, int frame) {
    long offsets[NUM_PARTS];
    FILE *file = fopen(path.c_str(), "wb");
    if (!file) return false;
    bool ok = writeStateParts(core, file, offsets);
    fclose(file);
    FILE *f = fopen((path + ".txt").c_str(), "w");
    if (!ok || !f) return false;
    fprintf(f, "frame %d savesize %d enum %u\n", frame, core->cartridgeNds.getSaveSize(), (unsigned)sizeof(NdsCmdMode));
    for (int i = 0; i < NUM_PARTS; i++)
        fprintf(f, "part %s %ld\n", statePartNames[i], offsets[i]);
    fclose(f);
    return true;
}

static int partIndex(const char *name) {
    for (int i = 0; i < NUM_PARTS; i++)
        if (!strcmp(name, statePartNames[i])) return i;
    return -1;
}

// Returns the frame the state was saved after, or -1. A converted copy goes to convPath (runs in parallel load
// the same state: each converts to its own file)
static int loadState(Core *core, const std::string &path, const std::string &convPath) {
    int frame, saveSize;
    unsigned enumSize;
    long offsets[NUM_PARTS];
    for (int i = 0; i < NUM_PARTS; i++) offsets[i] = -1;
    FILE *f = fopen((path + ".txt").c_str(), "r");
    if (!f) return -1;
    int n = fscanf(f, "frame %d savesize %d enum %u", &frame, &saveSize, &enumSize);
    char name[64];
    long off;
    while (fscanf(f, " part %63s %ld", name, &off) == 2)
        if (partIndex(name) >= 0) offsets[partIndex(name)] = off;
    fclose(f);
    if (n != 3) return -1;

    // Convert the two enum fields to this build's enum size
    std::string loadPath = path;
    unsigned here = sizeof(NdsCmdMode);
    if (sizeof(GXState) != here) return -1;
    if (enumSize != here) {
        long cmdMode = offsets[partIndex("cartridgeNds")], state = offsets[partIndex("gpu3D")];
        if (cmdMode < 0 || state < 0 || state < cmdMode) return -1;
        cmdMode += 4 + (saveSize > 0 ? saveSize : 0);   // after saveSize and the save memory (cartridge.cpp:163-164)
        FILE *in = fopen(path.c_str(), "rb");
        if (!in) return -1;
        std::vector<uint8_t> data;
        uint8_t buf[65536];
        size_t got;
        while ((got = fread(buf, 1, sizeof(buf), in)) > 0) data.insert(data.end(), buf, buf + got);
        fclose(in);
        if ((long)data.size() < state + (long)enumSize) return -1;
        std::vector<uint8_t> out;
        long fields[2] = { cmdMode, state };
        long pos = 0;
        for (int i = 0; i < 2; i++) {
            out.insert(out.end(), data.begin() + pos, data.begin() + fields[i]);
            for (unsigned b = 0; b < here; b++)
                out.push_back(b < enumSize ? data[fields[i] + b] : 0);
            pos = fields[i] + enumSize;
        }
        out.insert(out.end(), data.begin() + pos, data.end());
        loadPath = convPath;
        FILE *o = fopen(loadPath.c_str(), "wb");
        if (!o) return -1;
        fwrite(&out[0], 1, out.size(), o);
        fclose(o);
        printf("state %s: enums of %u bytes converted to %u (%s)\n", path.c_str(), enumSize, here, loadPath.c_str());
    }

    core->saveStates.setPath(loadPath, false);
    if (core->saveStates.checkState() != STATE_SUCCESS) return -1;
    if (saveSize > 0) core->cartridgeNds.resizeSave(saveSize, false);
    if (!core->saveStates.loadState()) return -1;
    return frame;
}

// statelayout=FILE: write a state to FILE at the end of the run and print where each part starts (compare the
// PC and ARM builds' output to find fields of different sizes)
static void stateLayout(Core *core, const char *path) {
    long offsets[NUM_PARTS];
    FILE *file = fopen(path, "wb");
    if (!file) return;
    writeStateParts(core, file, offsets);
    fclose(file);
    for (int i = 0; i < NUM_PARTS; i++)
        printf("statelayout %-16s %8ld\n", statePartNames[i], offsets[i]);
}

static uint32_t fnv1a(const uint32_t *data, size_t n) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++) {
        h ^= data[i] & 0xFFFFFF;
        h *= 16777619u;
    }
    return h;
}

static bool writePpm(const char *path, const uint32_t *fb, int w, int h) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    std::vector<uint8_t> row(w * 3);
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            uint32_t c = fb[y * w + x]; // 0xAABBGGRR (NooDS's RGB8 output)
            row[x * 3 + 0] = c >> 0;
            row[x * 3 + 1] = c >> 8;
            row[x * 3 + 2] = c >> 16;
        }
        fwrite(row.data(), 1, row.size(), f);
    }
    fclose(f);
    return true;
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: %s ROM FRAMES [dump=N+N] [out=PREFIX] [keys=SPEC] [audio=0|1] [arm7hle=0|1] "
            "[base=DIR] [quiet=1] [measure=N] [bracket=7|9] [args=FILE]\n", argv[0]);
        return 2;
    }
    // NooDS splits the ROM path at its last slash for the saves/states/cheats folders
    // (src/core/memory/cartridge.cpp:42-47) and throws without one
    std::string romPath = argv[1];
    if (romPath.find_first_of("/\\") == std::string::npos) romPath = "./" + romPath;
    const char *rom = romPath.c_str();
    int frames = atoi(argv[2]);
    std::vector<int> dumps;
    std::string outPrefix = "headless";
    std::vector<KeyRange> keys;
    std::vector<std::pair<int, std::string> > saveStates;
    std::string loadStatePath, layoutPath;
    int audio = 1, arm7hle = 0, quiet = 0, measure = 0;
    std::string base = ".";

    // args=FILE: more arguments from a file, separated by white space (newlib's semihosting
    // start-up drops command lines longer than its buffer, about 255 bytes: long keys= lists)
    std::vector<std::string> args;
    for (int i = 3; i < argc; i++) {
        if (strncmp(argv[i], "args=", 5)) { args.push_back(argv[i]); continue; }
        FILE *f = fopen(argv[i] + 5, "r");
        if (!f) { fprintf(stderr, "can't read %s\n", argv[i] + 5); return 2; }
        char word[4096];
        while (fscanf(f, "%4095s", word) == 1) args.push_back(word);
        fclose(f);
    }

    for (size_t i = 0; i < args.size(); i++) {
        if (!strncmp(args[i].c_str(), "args=", 5)) {   // args=FILE inside an args file: its words go here
            std::string path = args[i].substr(5);
            FILE *f = fopen(path.c_str(), "r");
            if (!f) { fprintf(stderr, "can't read %s\n", path.c_str()); return 2; }
            std::vector<std::string> words;
            char word[4096];
            while (fscanf(f, "%4095s", word) == 1) words.push_back(word);
            fclose(f);
            args.erase(args.begin() + i);
            args.insert(args.begin() + i, words.begin(), words.end());
            i--;
            continue;
        }
        const char *a = args[i].c_str();
        if (!strncmp(a, "dump=", 5)) {
            for (const char *p = a + 5; *p; ) {
                dumps.push_back(atoi(p));
                while (*p && *p != '+') p++;
                if (*p == '+') p++;
            }
        }
        else if (!strncmp(a, "out=", 4)) outPrefix = a + 4;
        else if (!strncmp(a, "keys=", 5)) {
            if (!parseKeys(a + 5, keys)) { fprintf(stderr, "bad keys=%s\n", a + 5); return 2; }
        }
        else if (!strncmp(a, "audio=", 6)) audio = atoi(a + 6);
        else if (!strncmp(a, "arm7hle=", 8)) arm7hle = atoi(a + 8);
        else if (!strncmp(a, "base=", 5)) base = a + 5;
        else if (!strncmp(a, "quiet=", 6)) quiet = atoi(a + 6);
        else if (!strncmp(a, "measure=", 8)) measure = atoi(a + 8);
        else if (!strncmp(a, "savestate=", 10)) {
            const char *colon = strchr(a + 10, ':');
            if (!colon || !colon[1]) { fprintf(stderr, "bad %s (savestate=N:FILE)\n", a); return 2; }
            saveStates.push_back(std::make_pair(atoi(a + 10), std::string(colon + 1)));
        }
        else if (!strncmp(a, "loadstate=", 10)) loadStatePath = a + 10;
        else if (!strncmp(a, "statelayout=", 12)) layoutPath = a + 12;
        else if (!strncmp(a, "bracket=", 8)) speed_bracket_arm7 = (atoi(a + 8) == 7);
        else if (a[0] == '-' && !a[1]) continue; // placeholder
        else { fprintf(stderr, "unknown argument %s\n", a); return 2; }
    }

    // NooDS settings for a single-threaded run with nothing to wait for
    Settings::basePath = base;
    Settings::directBoot = 1;   // HLE boot: no BIOS or firmware files
    Settings::romInRam = 1;     // the whole ROM in memory: no file reads while running
    Settings::fpsLimiter = 0;
    Settings::frameskip = 0;
    Settings::threaded2D = 0;
    Settings::threaded3D = 0;
    Settings::highRes3D = 0;
    Settings::screenGhost = 0;
    Settings::screenFilter = 0; // native 256x192 output from getFrame
    Settings::emulateAudio = audio;
    Settings::audio16Bit = 1;
    Settings::dsiMode = 0;
    Settings::arm7Hle = arm7hle;
    Settings::savesFolder = 1;
    Settings::statesFolder = 1;
    Settings::cheatsFolder = 1;
    // Paths that don't exist: NooDS falls back to its HLE BIOS and a generated firmware
    Settings::ndsBios9Path = base + "/no-bios9.bin";
    Settings::ndsBios7Path = base + "/no-bios7.bin";
    Settings::ndsFirmPath = base + "/no-firmware.bin";
    Settings::gbaBiosPath = base + "/no-gba-bios.bin";

    Core *core;
    try {
        core = new Core(rom);
    }
    catch (CoreError e) {
        fprintf(stderr, "NooDS couldn't start %s: error %d\n", rom, (int)e);
        return 1;
    }
    catch (std::bad_alloc &e) {
        fprintf(stderr, "out of memory starting NooDS (sizeof(Core) = %u bytes)\n", (unsigned)sizeof(Core));
        return 1;
    }
    printf("sizeof(Core) %u (Memory %u, Gpu3DRenderer %u)\n", (unsigned)sizeof(Core), (unsigned)sizeof(Memory),
        (unsigned)sizeof(Gpu3DRenderer));

    int start = 0;
    if (!loadStatePath.empty()) {
        int saved = loadState(core, loadStatePath, outPrefix + ".state");
        if (saved < 0) { fprintf(stderr, "can't load the state %s (and %s.txt)\n", loadStatePath.c_str(),
            loadStatePath.c_str()); return 1; }
        start = saved + 1;
        printf("loaded %s: frames %d-%d\n", loadStatePath.c_str(), start, frames - 1);
    }

    static uint32_t fb[256 * 192 * 2];
    uint64_t total9 = 0, total7 = 0;
    printf("rom %s frames %d audio %d arm7hle %d\n", rom, frames, audio, arm7hle);

    for (int f = start; f < frames; f++) {
        // Input for this frame: release everything, then press what's held now
        bool touch = false;
        for (int k = 0; k < 12; k++) core->input.releaseKey(k);
        for (size_t i = 0; i < keys.size(); i++) {
            if (f < keys[i].from || f > keys[i].to) continue;
            if (keys[i].key >= 0) core->input.pressKey(keys[i].key);
            else { core->spi.setTouch(keys[i].x, keys[i].y); touch = true; }
        }
        if (touch) core->input.pressScreen();
        else { core->input.releaseScreen(); core->spi.clearTouch(); }

        if (f >= measure) timing_frame_mark(f);
        speed_ops[0] = speed_ops[1] = 0;
        do core->runCore(); while (!core->gpu.getFrame(fb, false));
        if (f >= measure) {
            total9 += speed_ops[0];
            total7 += speed_ops[1];
        }
        // The end of the last frame, before its hash and dump: the plugin's per-frame counts end here
        // (its per-address totals go on to the exit, a hash and dump of 256x384 pixels at most)
        if (f == frames - 1) timing_frame_mark(frames);

        bool dump = false;
        for (size_t i = 0; i < dumps.size(); i++) dump |= (dumps[i] == f);
        if (!quiet || dump)
            printf("frame %d arm9 %u arm7 %u hash %08x\n", f, speed_ops[0], speed_ops[1], fnv1a(fb, 256 * 192 * 2));
        if (dump) {
            char path[512];
            snprintf(path, sizeof(path), "%s_f%04d.ppm", outPrefix.c_str(), f);
            if (!writePpm(path, fb, 256, 384)) fprintf(stderr, "can't write %s\n", path);
        }
        for (size_t i = 0; i < saveStates.size(); i++) {
            if (saveStates[i].first != f) continue;
            if (saveState(core, saveStates[i].second, f)) printf("frame %d: saved %s\n", f, saveStates[i].second.c_str());
            else { fprintf(stderr, "can't write the state %s\n", saveStates[i].second.c_str()); return 1; }
        }
    }
    if (!layoutPath.empty()) stateLayout(core, layoutPath.c_str());
    int first = measure > start ? measure : start;
    int counted = frames > first ? frames - first : 1;
    printf("done %d frames; frames %d-%d: guest instructions per frame: arm9 %.0f arm7 %.0f (0 unless built "
        "with speed_hooks.h)\n", frames, first, frames - 1, (double)total9 / counted, (double)total7 / counted);
    fflush(stdout);
    _exit(0); // skip NooDS's destructors (save writing, thread joins)
}
