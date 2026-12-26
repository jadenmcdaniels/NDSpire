// dec06-geom stage 0: the probe (geom_s0probe.h). PC build with GEOMS0=1 only; prints its tables at exit to stderr
// (and to $S0P_OUT when set). Counts only: nothing here changes what the engine does.
#ifdef GEOM_S0PROBE
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include "../../noods/core/gpu/gpu_3d.h"
#include "geom_s0probe.h"

namespace {
enum { CX_BUILD, CX_EAGER, CX_CATCHUP, CX_OTHER, CX_N };
const char *cxName[CX_N] = { "build (replays in / out)", "eager (runCommands)", "catch-up (skip mode, tests)", "other (compaction, state replay)" };
enum { F_KEPT = 1, F_CULL = 2, F_OUT = 4, F_CLIP0 = 8, F_FULL = 16, F_POLY = 32 };
struct Vtx { uint8_t fate, ptype; int32_t col, tex; };
struct Attr { uint8_t cmd, lit, spec, xform, used; };
struct Op { uint8_t cmd, mode, live; };

struct Tot {
    uint64_t swaps, replays, replayOut, cmd[CX_N][256];
    uint64_t vtx[4], vtxKept[4], vtxWaste[4][6];      // by polygon type; waste: culled only, outside only, clip0,
                                                      // mixed, in no polygon, list full
    uint64_t poly[7], polyByType[4][7];               // outcome kind 0..6
    uint64_t dropped;                                 // vertices dropped (list full)
    uint64_t attr[3], attrUsed[3];                    // COLOR, NORMAL, TEXCOORD executed in the build; used by a kept vertex
    uint64_t nLit, nLitUsed, nSpec, nSpecUsed, nUnlit, tX, tXUsed, tMode3;
    uint64_t op[16][3];                               // matrix commands in the build by command - 0x10: live, dead, open at the end
    uint64_t catchOps[16], catchUps;
    uint64_t rebuild[5], reads[2];
    uint64_t dropArm[3];                              // separate polygons dropped (not culled) in a build: skimArm 0, 1, > 1
    uint64_t skimCode[4], skimStop[256], skimPolys[6], skimExec;
} T;

int ctxReplay = 0;     // replays in progress (how != STATE)
int ctxCatch = 0;
std::vector<Vtx> vs;   // this build's vertices, by submission order
uint32_t ring[4];      // the last four submitted (indices into vs)
uint32_t ringN = 0;
std::vector<Attr> as;  // this build's COLOR / NORMAL / TEXCOORD commands
int32_t colId = -1, texId = -1;
std::vector<Op> ops;
std::vector<uint32_t> pend[4]; // P, C, D, T: ops whose result is not read yet
bool started = false;

int ctxOf(Gpu3D *g) {
    if (ctxCatch) return CX_CATCHUP;
    if (ctxReplay) return CX_BUILD;
    (void)g;
    return CX_OTHER; // (refined by the callers: eager = not skipping)
}

void markRead(int m) {
    for (uint32_t id : pend[m]) ops[id].live = 1;
    pend[m].clear();
}
void markReplace(int m) { pend[m].clear(); }
void pushPend(int m, uint32_t id) { pend[m].push_back(id); }

void flushBuild() {
    // the vertices' fates
    for (const Vtx &v : vs) {
        int t = v.ptype & 3;
        T.vtx[t]++;
        if (v.fate & F_KEPT) {
            T.vtxKept[t]++;
            if (v.col >= 0) as[v.col].used = 1;
            if (v.tex >= 0) as[v.tex].used = 1;
            continue;
        }
        uint8_t f = v.fate;
        int k;
        if (f & F_FULL) k = 5;
        else if (!(f & F_POLY)) k = 4;
        else if (f == (F_POLY | F_CULL)) k = 0;
        else if (f == (F_POLY | F_OUT)) k = 1;
        else if (f == (F_POLY | F_CLIP0)) k = 2;
        else k = 3;
        T.vtxWaste[t][k]++;
    }
    for (const Attr &a : as) {
        int k = a.cmd - 0x20;
        T.attr[k]++;
        T.attrUsed[k] += a.used;
        if (a.cmd == 0x21) {
            if (a.lit) { T.nLit++; T.nLitUsed += a.used; }
            else T.nUnlit++;
            if (a.spec) { T.nSpec++; T.nSpecUsed += a.used; }
        }
        if (a.cmd == 0x22 && a.xform) { T.tX++; T.tXUsed += a.used; }
    }
    for (int m = 0; m < 4; m++) for (uint32_t id : pend[m]) if (!ops[id].live) ops[id].live = 2;
    for (const Op &o : ops) T.op[o.cmd - 0x10][o.live == 1 ? 0 : o.live == 2 ? 2 : 1]++;
    vs.clear(); as.clear(); ops.clear();
    for (int m = 0; m < 4; m++) pend[m].clear();
    ringN = 0; colId = texId = -1;
}

void report();
void start() { if (!started) { started = true; atexit(report); } }

void report() {
    if (!ctxReplay) flushBuild();
    FILE *outs[2] = { stderr, nullptr };
    const char *op = getenv("S0P_OUT");
    if (op) outs[1] = fopen(op, "w");
    double s = T.replays ? (double)T.replays : (T.swaps ? (double)T.swaps : 1);
    static const char *cn[256] = {};
    cn[0x10] = "MTX_MODE"; cn[0x11] = "MTX_PUSH"; cn[0x12] = "MTX_POP"; cn[0x13] = "MTX_STORE"; cn[0x14] = "MTX_RESTORE";
    cn[0x15] = "MTX_IDENTITY"; cn[0x16] = "MTX_LOAD_4x4"; cn[0x17] = "MTX_LOAD_4x3"; cn[0x18] = "MTX_MULT_4x4";
    cn[0x19] = "MTX_MULT_4x3"; cn[0x1A] = "MTX_MULT_3x3"; cn[0x1B] = "MTX_SCALE"; cn[0x1C] = "MTX_TRANS";
    cn[0x20] = "COLOR"; cn[0x21] = "NORMAL"; cn[0x22] = "TEXCOORD"; cn[0x23] = "VTX_16"; cn[0x24] = "VTX_10";
    cn[0x25] = "VTX_XY"; cn[0x26] = "VTX_XZ"; cn[0x27] = "VTX_YZ"; cn[0x28] = "VTX_DIFF"; cn[0x29] = "POLYGON_ATTR";
    cn[0x2A] = "TEXIMAGE_PARAM"; cn[0x2B] = "PLTT_BASE"; cn[0x30] = "DIF_AMB"; cn[0x31] = "SPE_EMI";
    cn[0x32] = "LIGHT_VECTOR"; cn[0x33] = "LIGHT_COLOR"; cn[0x34] = "SHININESS"; cn[0x40] = "BEGIN_VTXS";
    cn[0x41] = "END_VTXS"; cn[0x50] = "SWAP_BUFFERS"; cn[0x60] = "VIEWPORT"; cn[0x70] = "BOX_TEST"; cn[0x71] = "POS_TEST";
    cn[0x72] = "VEC_TEST";
    static const char *pt[4] = { "sep tris", "sep quads", "tri strips", "quad strips" };
    static const char *wk[6] = { "culled", "outside X/Y", "clipped to nothing", "mixed", "in no polygon", "list full" };
    static const char *ok[7] = { "kept inside", "culled", "outside X/Y", "clipped to nothing", "clipped, kept", "?", "list full" };
    for (FILE *f : outs) {
        if (!f) continue;
        fprintf(f, "s0probe: swaps %llu, build replays %llu (out %llu); per %s below\n",
                (unsigned long long)T.swaps, (unsigned long long)T.replays, (unsigned long long)T.replayOut,
                T.replays ? "replay" : "swap");
        for (int c = 0; c < CX_N; c++) {
            uint64_t all = 0;
            for (int k = 0; k < 256; k++) all += T.cmd[c][k];
            if (!all) continue;
            fprintf(f, "commands executed, %s: %.1f\n ", cxName[c], all / s);
            int n = 0;
            for (int k = 0; k < 256; k++) if (T.cmd[c][k]) {
                fprintf(f, " %s %.1f", cn[k] ? cn[k] : "?", T.cmd[c][k] / s);
                if (++n % 8 == 0) fprintf(f, "\n ");
            }
            fprintf(f, "\n");
        }
        uint64_t va = 0, vk = 0;
        for (int t = 0; t < 4; t++) { va += T.vtx[t]; vk += T.vtxKept[t]; }
        fprintf(f, "vertices executed (transformed) %.1f: in a drawn polygon %.1f, in none %.1f; dropped (list full) %.1f\n",
                va / s, vk / s, (va - vk) / s, T.dropped / s);
        for (int t = 0; t < 4; t++) {
            if (!T.vtx[t]) continue;
            fprintf(f, "  %-11s %.1f: drawn %.1f; in none:", pt[t], T.vtx[t] / s, T.vtxKept[t] / s);
            for (int k = 0; k < 6; k++) fprintf(f, " %s %.1f", wk[k], T.vtxWaste[t][k] / s);
            fprintf(f, "\n");
        }
        uint64_t pa = 0;
        for (int k = 0; k < 7; k++) pa += T.poly[k];
        fprintf(f, "polygons formed %.1f:", pa / s);
        for (int k = 0; k < 7; k++) if (T.poly[k]) fprintf(f, " %s %.1f", ok[k], T.poly[k] / s);
        fprintf(f, "\n");
        for (int t = 0; t < 4; t++) {
            uint64_t a = 0;
            for (int k = 0; k < 7; k++) a += T.polyByType[t][k];
            if (!a) continue;
            fprintf(f, "  %-11s %.1f:", pt[t], a / s);
            for (int k = 0; k < 7; k++) if (T.polyByType[t][k]) fprintf(f, " %s %.1f", ok[k], T.polyByType[t][k] / s);
            fprintf(f, "\n");
        }
        fprintf(f, "attributes executed in the build (used by a drawn vertex): COLOR %.1f (%.1f), NORMAL %.1f (%.1f), TEXCOORD %.1f (%.1f)\n",
                T.attr[0] / s, T.attrUsed[0] / s, T.attr[1] / s, T.attrUsed[1] / s, T.attr[2] / s, T.attrUsed[2] / s);
        fprintf(f, "  NORMAL lit %.1f (used %.1f), with specular %.1f (used %.1f), unlit %.1f; TEXCOORD transformed (mode 1) %.1f (used %.1f); vertices in texture mode 3 %.1f\n",
                T.nLit / s, T.nLitUsed / s, T.nSpec / s, T.nSpecUsed / s, T.nUnlit / s, T.tX / s, T.tXUsed / s, T.tMode3 / s);
        fprintf(f, "matrix commands in the build: live (read before replaced) / dead (replaced unread) / open at the build's end\n");
        uint64_t L = 0, D = 0, O = 0;
        for (int k = 0; k < 13; k++) {
            uint64_t *o = T.op[k];
            if (!(o[0] | o[1] | o[2])) continue;
            L += o[0]; D += o[1]; O += o[2];
            fprintf(f, "  %-13s %.1f / %.1f / %.1f\n", cn[0x10 + k], o[0] / s, o[1] / s, o[2] / s);
        }
        fprintf(f, "  all           %.1f / %.1f / %.1f\n", L / s, D / s, O / s);
        fprintf(f, "catch-ups %.2f a replay, matrix commands applied in them:", T.catchUps / s);
        for (int k = 0; k < 13; k++) if (T.catchOps[k]) fprintf(f, " %s %.1f", cn[0x10 + k], T.catchOps[k] / s);
        fprintf(f, "\nclip matrix rebuilt: at a vertex %.1f, BOX_TEST %.1f, POS_TEST %.1f, CLIPMTX read %.1f, at a replay's recorded read %.1f; CLIPMTX / VECMTX reads %.1f / %.1f\n",
                T.rebuild[0] / s, T.rebuild[1] / s, T.rebuild[2] / s, T.rebuild[3] / s, T.rebuild[4] / s, T.reads[0] / s, T.reads[1] / s);
        fprintf(f, "separate polygons dropped (not culled) in a build: no skim may start (exit, replay of a window) %.1f, may start %.1f, backoff %.1f\n",
                T.dropArm[0] / s, T.dropArm[1] / s, T.dropArm[2] / s);
        fprintf(f, "stream skims ended: segment end %.1f, vertex failed %.1f, other command %.1f; commands executed at the ends %.1f\n",
                T.skimCode[0] / s, T.skimCode[2] / s, T.skimCode[3] / s, T.skimExec / s);
        fprintf(f, "  polygons skimmed a skim: 0 %.1f, 1 %.1f, 2 %.1f, 3-7 %.1f, 8-31 %.1f, 32+ %.1f\n  other command:",
                T.skimPolys[0] / s, T.skimPolys[1] / s, T.skimPolys[2] / s, T.skimPolys[3] / s, T.skimPolys[4] / s, T.skimPolys[5] / s);
        for (int k = 0; k < 256; k++) if (T.skimStop[k]) fprintf(f, " %s %.1f", cn[k] ? cn[k] : "?", T.skimStop[k] / s);
        fprintf(f, "\n");
        if (f != stderr) fclose(f);
    }
}
} // namespace

void S0Probe::replay(Gpu3D *g, int how, bool begin) {
    (void)g;
    start();
    if (how == 2) return; // (REPLAY_STATE: in skip mode's semantics, no list)
    if (begin) {
        if (!ctxReplay) flushBuild(); // (the eager work before it, as its own build)
        ctxReplay++;
        T.replays++;
        if (how == 1) T.replayOut++;
    }
    else if (--ctxReplay == 0) flushBuild();
}

void S0Probe::drop(Gpu3D *g, uint32_t arm) {
    int c = ctxOf(g);
    if (c == CX_OTHER && !g->skipping()) c = CX_EAGER;
    if (c != CX_BUILD && c != CX_EAGER) return;
    T.dropArm[arm == 0 ? 0 : arm == 1 ? 1 : 2]++;
}

void S0Probe::skimEnd(Gpu3D *g, uint32_t code, uint32_t cmd, uint32_t polys, uint32_t exec) {
    (void)g;
    T.skimCode[code & 3]++;
    if (code == 3) T.skimStop[cmd & 255]++;
    T.skimPolys[polys == 0 ? 0 : polys == 1 ? 1 : polys == 2 ? 2 : polys < 8 ? 3 : polys < 32 ? 4 : 5]++;
    T.skimExec += exec;
}

void S0Probe::catchUp(Gpu3D *g, bool begin) {
    (void)g;
    if (begin) { ctxCatch++; T.catchUps++; }
    else ctxCatch--;
}

void S0Probe::clipRebuild(Gpu3D *g, int site) {
    int c = ctxOf(g);
    if (c == CX_OTHER && !g->skipping()) c = CX_EAGER;
    if (c == CX_BUILD || c == CX_EAGER) {
        T.rebuild[site]++;
        if (site == 4) { markRead(0); markRead(1); }
    }
}

void S0Probe::mtxRead(Gpu3D *g, int which) {
    (void)g;
    T.reads[which]++;
    if (which == 0) { markRead(0); markRead(1); }
    else markRead(2);
}

void S0Probe::vertex(Gpu3D *g) {
    start();
    int c = ctxOf(g);
    if (c == CX_OTHER && !g->skipping()) c = CX_EAGER;
    if (c != CX_BUILD && c != CX_EAGER) return;
    Vtx v;
    v.fate = 0;
    v.ptype = (uint8_t)g->polygonType;
    v.col = colId;
    v.tex = texId;
    if (g->textureCoordMode == 3) { T.tMode3++; markRead(3); }
    markRead(0); markRead(1);
    uint32_t id = (uint32_t)vs.size();
    vs.push_back(v);
    ring[ringN++ & 3] = id;
}

void S0Probe::ev(Gpu3D *g, uint32_t kind, uint32_t a, uint32_t b) {
    (void)a; (void)b;
    start();
    if (kind == 0x202) { T.swaps++; if (!ctxReplay && !g->skipping()) flushBuild(); return; }
    int c = ctxOf(g);
    if (c == CX_OTHER && !g->skipping()) c = CX_EAGER;
    if (kind == 0x201) { if (c == CX_BUILD || c == CX_EAGER) T.dropped++; return; }
    if (kind == 0x200) {
        if (c != CX_BUILD && c != CX_EAGER) return;
        uint32_t k = a > 6 ? 5 : a;
        T.poly[k]++;
        T.polyByType[g->polygonType & 3][k]++;
        uint8_t bit = k == 0 || k == 4 ? F_KEPT : k == 1 ? F_CULL : k == 2 ? F_OUT : k == 3 ? F_CLIP0 : F_FULL;
        uint32_t size = 3 + (g->polygonType & 1);
        for (uint32_t j = 0; j < size && j < ringN; j++) vs[ring[(ringN - 1 - j) & 3]].fate |= bit | F_POLY;
        return;
    }
    if (kind >= 0x100) return;
    T.cmd[c][kind]++;
    if (c == CX_CATCHUP) { if (kind >= 0x10 && kind <= 0x1C) T.catchOps[kind - 0x10]++; return; }
    if (c != CX_BUILD && c != CX_EAGER) return;
    uint32_t mode = g->matrixMode & 3;
    if (kind >= 0x10 && kind <= 0x1C) {
        // the matrices a command reads (R) and replaces (P) or modifies (M): bits P0 C1 D2 T3
        uint32_t sel = mode == 0 ? 1 : mode == 1 ? 2 : mode == 2 ? 6 : 8;
        uint32_t stk = mode == 0 ? 1 : mode < 3 ? 6 : 8; // (the stack commands: coordinate and direction together)
        uint32_t R = 0, P = 0, M = 0;
        switch (kind) {
            case 0x10: break;
            case 0x11: case 0x13: R = stk; break;
            case 0x12: case 0x14: P = stk; break;
            case 0x15: case 0x16: case 0x17: P = sel; break;
            case 0x1B: M = mode == 2 ? 2 : sel; break;
            default: M = sel; break;
        }
        for (int m = 0; m < 4; m++) if (R >> m & 1) markRead(m);
        if (kind == 0x10 || R) { ops.push_back(Op{ (uint8_t)kind, (uint8_t)mode, 1 }); return; }
        uint32_t id = (uint32_t)ops.size();
        ops.push_back(Op{ (uint8_t)kind, (uint8_t)mode, 0 });
        for (int m = 0; m < 4; m++) {
            if (P >> m & 1) { markReplace(m); pushPend(m, id); }
            if (M >> m & 1) pushPend(m, id);
        }
        return;
    }
    switch (kind) {
        case 0x20: colId = (int32_t)as.size(); as.push_back(Attr{ 0x20, 0, 0, 0, 0 }); break;
        case 0x21: {
            uint32_t lights = g->enabledLights & 0xF;
            Attr at{ 0x21, (uint8_t)(lights != 0), (uint8_t)((lights & g->lightSpecMask) != 0), 0, 0 };
            colId = (int32_t)as.size();
            if (g->textureCoordMode == 2) { texId = colId; markRead(3); }
            if (lights) markRead(2);
            as.push_back(at);
            break;
        }
        case 0x22: {
            texId = (int32_t)as.size();
            uint8_t x = g->textureCoordMode == 1;
            if (x) markRead(3);
            as.push_back(Attr{ 0x22, 0, 0, x, 0 });
            break;
        }
        case 0x70: case 0x71: markRead(0); markRead(1); break;
        case 0x72: markRead(2); break;
    }
}
#endif
