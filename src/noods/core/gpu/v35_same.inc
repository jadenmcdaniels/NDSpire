// Included at the end of gpu_3d.cpp: functions added before others there would no longer match the profile in pgo/,
// and these are kept out of it (no_profile_instrument_function). On ARM they sit in .palext so nothing else moves.
// Another command list can finish as the very polygons of a stored view (objects sent in another order, or culled).
// A sample of the finished prefix narrows the search. The candidate's prefix is then rebuilt via replayPrefixFast35
// (in geom_v35_fast.cpp, using the live display-list cache's AABB culling and fast quad chunks whenever intact) in
// the renderer's scan ring, which is not in use yet, and compared whole. The replay leaves the engine as it was.
#include "../../../video/geom/geom_v35_fast.h"
extern "C" { int nds_viewmatch = 1; } // headless viewmatch=0|1
namespace live35 {
static_assert(sizeof(Block) == sizeof(Fast35Block) && offsetof(Block, start) == offsetof(Fast35Block, start),
              "Fast35Block layout");
static_assert(sizeof(Witness) == sizeof(Fast35Witness) && offsetof(Witness, at) == offsetof(Fast35Witness, at),
              "Fast35Witness layout");
#ifdef __arm__
#define V35_SAME_ATTR __attribute__((noinline, no_profile_instrument_function, section(".palext")))
#define V35_SAME_EXT  __attribute__((no_profile_instrument_function, section(".palext")))
#else
#define V35_SAME_ATTR __attribute__((noinline, no_profile_instrument_function))
#define V35_SAME_EXT  __attribute__((no_profile_instrument_function))
#endif
struct SameState {
    U sample[256];
    H tried[256];
};
static SameState *sameSt;
static U sameEpoch;
static V35_SAME_ATTR U sampleOf(const View &v) {
    U h = (v.pre * 2654435761u) ^ (v.pv * 2246822519u) ^ v.vc;
    for (U j = 0; j < v.pv; j += 13) {
        const Vertex &t = verts[j];
        h = ((h ^ U(t.x) ^ (U(t.y) << 9)) * 16777619u) ^ U(t.z);
        h ^= h >> 15;
    }
    return h ? h : 1;
}
static V35_SAME_ATTR U same(U id, const void *polys, U bg) {
    if (sameEpoch != epoch) {
        sameSt = nullptr;
        sameEpoch = epoch;
    }
    View &w = mem->views[id - 1];
    if (!w.pre || bg < w.pre || !pref) return 0;
    if (!sameSt) {
        B *p = (B *)v35_take((sizeof(SameState) + 7u) & ~7u);
        if (!p) return 0;
        sameSt = (SameState *)(void *)p;
        memset(sameSt, 0, sizeof *sameSt);
    }
    U h = sameSt->sample[id - 1];
    if (!h) {
        ensurePolyDecoded(polys);
        h = sameSt->sample[id - 1] = sampleOf(w);
    }
    U stored = v35_stored_count();
    if (!stored || sameSt->tried[id - 1] == (H)stored) return 0;
    sameSt->tried[id - 1] = (H)stored;
    ensurePolyDecoded(polys);
    for (U i = 0; i < nview; i++) {
        View &v = mem->views[i];
        const Entry35 &e = pref->memo[i];
        if (sameSt->sample[i] != h || i + 1 == id || !e.payload || v35_owner_of(i + 1) != i + 1 ||
            !v35_cached(i + 1) || v.pre != w.pre || v.pv != w.pv || v.vc != w.vc || v.bg != w.bg || v.end != w.end)
            continue;
        U nvb = (e.high > v.vc ? e.high : v.vc) * sizeof(Vertex);
        B *s = (B *)v35_stage(nvb + v.pre * sizeof(_Polygon));
        if (!s) continue;
        Vertex *vert = (Vertex *)(void *)s;
        _Polygon *poly = (_Polygon *)(void *)(s + nvb);
        Fast35Args args = {
            reinterpret_cast<const uint16_t *>(v.offset),
            mem->initial[v.input],
            reinterpret_cast<const Fast35Block *>(mem->blocks),
            reinterpret_cast<const Fast35Witness *>(mem->files),
            mem->slots,
            mem->normalized,
            v.n,
            v.pre,
            v.stat,
            bank == owner,
        };
        U keepHigh = high;
        high = ~0u;
        owner->replayPrefixFast35(&args, e.ws, vert, poly);
        high = keepHigh;
        for (int k = 0; k < 2; k++)
            if (wsSide.buf[k] == poly) { wsSide.buf[k] = nullptr; wsSide.n[k] = 0; }
        if (memcmp(vert, verts, v.pv * sizeof(Vertex)) || memcmp(poly, out, v.pre * sizeof(_Polygon)) ||
            !checktail(v, v.pre, bg, v.end))
            continue;
        warm = true;   // (a view came back)
        return i + 1;
    }
    return 0;
}
} // namespace live35
// Call right after v35_key returned id for the same lists, before anything is drawn.
extern "C" V35_SAME_EXT unsigned v35_same(unsigned id, const void *polys, unsigned bg) { return nds_viewmatch ? live35::same(id, polys, bg) : 0; }
