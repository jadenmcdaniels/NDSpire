// Included at the end of gpu_3d.cpp: functions added before others there would no longer match the profile in pgo/,
// and these are kept out of it (no_profile_instrument_function).
// Another command list can finish as the very polygons of a stored view (objects sent in another order, or culled).
// A sample of the finished prefix narrows the search. The candidate's prefix is then rebuilt from its certified
// commands in the renderer's scan ring, which is not in use yet, and compared whole. The replay leaves the engine as
// it was. The view then stands for the stored one: its own commands and tail are kept and checked as any view's.
extern "C" { int nds_viewmatch = 1; uint32_t nds_vm_tries, nds_vm_rebuilds, nds_vm_matches; } // headless viewmatch=0|1; counts
namespace live35 {
static U sample[256], sampleEpoch;   // of each view's finished prefix, 0: not taken
static __attribute__((noinline, no_profile_instrument_function)) U sampleOf(const View &v) {
    U h = (v.pre * 2654435761u) ^ (v.pv * 2246822519u) ^ v.vc;
    for (U j = 0; j < v.pv; j += 13) {
        const Vertex &t = verts[j];
        h = ((h ^ U(t.x) ^ (U(t.y) << 9)) * 16777619u) ^ U(t.z);
        h ^= h >> 15;
    }
    return h ? h : 1;
}
static __attribute__((noinline, no_profile_instrument_function)) U same(U id, const void *polys, U bg) {
    if (sampleEpoch != epoch) {
        memset(sample, 0, sizeof sample);
        sampleEpoch = epoch;
    }
    View &w = mem->views[id - 1];
    if (sample[id - 1] || !w.pre || bg < w.pre || !pref) return 0;
    ensurePolyDecoded(polys);
    U h = sample[id - 1] = sampleOf(w);
    nds_vm_tries++;
    for (U i = 0; i < nview; i++) {
        View &v = mem->views[i];
        const Entry35 &e = pref->memo[i];
        if (sample[i] != h || i + 1 == id || !e.payload || !v35_cached(i + 1) || v.pre != w.pre || v.pv != w.pv ||
            v.vc != w.vc || v.bg != w.bg || v.end != w.end)
            continue;
        U nvb = (e.high > v.vc ? e.high : v.vc) * sizeof(Vertex);
        B *s = (B *)v35_stage(nvb + v.pre * sizeof(_Polygon));
        if (!s) continue;
        Vertex *vert = (Vertex *)(void *)s;
        _Polygon *poly = (_Polygon *)(void *)(s + nvb);
        nds_vm_rebuilds++;
        owner->replayPrefix35(&v, e.ws, vert, poly, false);
        if (memcmp(vert, verts, v.pv * sizeof(Vertex)) || memcmp(poly, out, v.pre * sizeof(_Polygon)) ||
            !checktail(v, v.pre, bg, v.end))
            continue;
        nds_vm_matches++;
        warm = true;   // (a view came back)
        return i + 1;
    }
    return 0;
}
} // namespace live35
// Call right after v35_key returned id for the same lists, before anything is drawn.
extern "C" __attribute__((no_profile_instrument_function)) unsigned v35_same(unsigned id, const void *polys, unsigned bg) { return nds_viewmatch ? live35::same(id, polys, bg) : 0; }
