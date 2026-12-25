// Included inside live35 by v35_key.inc.
// Cut-state snapshot prefix pool: each admitted view stores ONLY its delta
// against pref->basis (~200 B), polygon[0] (32 B), and the tiny unprojected
// raw tail at the cut (~96 B) — ~330 B per view, fitting all 256 views in
// <100 KiB with zero vertex/polygon encoding overhead on cold admissions.
// Full prefix vertices/polygons are reconstructed on demand from View's
// certified command blocks only on a rare v35_try miss, V35_VERIFY, or saveState.
constexpr U stateWords = 264;
// Longest raw tail [pv, high) a view keeps: replayPrefix35 holds a live one in Pool::normalized.
constexpr U maxTail35 = 480;
static_assert(offsetof(_Polygon, vertices) == 18 && sizeof(_Polygon) == 32 && sizeof(Vertex) == 24,
              "prefix layout");
static_assert(3 * stateWords + 1 <= sizeof(Pool::normalized) / 4, "prefix scratch");
struct StaleEntry35 {
    const View *v; // nullptr = live non-deferred cover of [0..vEnd) / [0..pEnd)
    H pre, pv, vEnd, pEnd;
    B ws;
};
struct Entry35 {
    const B *payload;
    H high;
    B ws, seen;
};
struct Prefix35 {
    Entry35 memo[256];
    U basis[stateWords];
    StaleEntry35 staleHist[2][32];
    U staleN[2];
    bool hasBasis;
};
static Prefix35 *pref;
static U prefixBytes;
static U &high = GEOM_V35_HIGH; // (W1.2: beside the vertex kernel's data; ~0u until a prefix is recorded)
static bool full35;
struct Deferred35 {
    Gpu3D *gpu;
    const View *v;
    Vertex *vert;
    _Polygon *poly;
    H pre, pv, vEnd, pEnd;
    B ws;
};
static Deferred35 deferred[2];
static int deferredCur = -1;
static U skipWsPre;
// Pause admissions, never lookups: at one eighth and half capacity, let as
// many new views pass unadmitted as there are views, unless a hit on an
// earlier view after another one has already shown that views recur. A walk
// that never returns then pays fewer cold admissions; a returning one stays
// warm. (b0d1851 paused the lookups too, which lost a revisit's hits.)
static constexpr U firstBudget = sizeof(Pool::views) / sizeof(View);
static U pause35, nextBudget = firstBudget, previousView;
static bool warm;
static void observe35(const View &v) {
    if (warm) return;
    U id = 1 + (&v - mem->views);
    warm = v.pre && previousView && previousView != id;
    previousView = id;
}
static bool sample35() {
    if (warm) return true;
    if (nview >= nextBudget) {
        pause35 = nextBudget;
        nextBudget *= 4;
    }
    if (!pause35) return true;
    --pause35;
    return false;
}
static void stopPrefix() {
    high = ~0u;
    deferredCur = -1;
    skipWsPre = 0;
    previousView = 0;
    warm = false;
    pause35 = 0;
    nextBudget = firstBudget;
}
static void reset35() {
    stopPrefix();
    deferred[0] = {};
    deferred[1] = {};
    pref = nullptr;
    full35 = false;
    prefixBytes = 0;
}
// The entire input buffer is serialized, including discarded vertices.
// Track the contiguous range actually written. A culled list can advance
// the count without storing vertices. Reject gaps and projection over
// unwritten data. The sentinel also disables recording outside the prefix.
static inline void note(U v, U size) {
    if (v > high) high = (v - high > size) ? ~0u : v;
}
static B *take35(U n) {
    if (n <= 850u * 1024 - prefixBytes) {
        n = (n + 7u) & ~7u;
        B *p = (B *)v35_take(n);
        if (p) {
            prefixBytes += n;
            return p;
        }
    }
    full35 = true;
    return nullptr;
}
static inline bool hasStale(int b) { return pref && pref->staleN[b]; }
static void pushStale(int b, const View *v, H pre, H pv, H vEnd, H pEnd, B ws) {
    if (!pref) return;
    StaleEntry35 *hist = pref->staleHist[b];
    U n = pref->staleN[b];
    // Prune older entries completely covered by this newer entry.
    while (n && hist[n - 1].vEnd <= vEnd && hist[n - 1].pEnd <= pEnd) n--;
    if (!v && n == 0) {
        pref->staleN[b] = 0;
        return;
    }
    if (n < 32) {
        hist[n++] = {v, pre, pv, vEnd, pEnd, ws};
    } else {
        memmove(&hist[0], &hist[1], 31 * sizeof(StaleEntry35));
        hist[31] = {v, pre, pv, vEnd, pEnd, ws};
    }
    pref->staleN[b] = n;
}
static __attribute__((noinline)) void materializeBuf(Deferred35 &d) {
    if (!d.gpu) return;
    Gpu3D *gpu = d.gpu;
    const View *v = d.v;
    B ws = d.ws;
    Vertex *vert = d.vert;
    _Polygon *poly = d.poly;
    d.gpu = nullptr;
    gpu->replayPrefix35(v, ws, vert, poly, true);
}
static void ensureBufDecoded(Gpu3D *gpu, int idx) {
    if (deferred[idx].gpu && (!gpu || deferred[idx].gpu == gpu)) materializeBuf(deferred[idx]);
}
static void ensureAllDecoded(Gpu3D *gpu) {
    ensureBufDecoded(gpu, 0);
    ensureBufDecoded(gpu, 1);
    if (pref) pref->staleN[0] = pref->staleN[1] = 0;
}
static __attribute__((noinline, cold)) void ensureSaveState(Gpu3D *gpu, int inIdx, U vtxIn, U polyIn, U vtxOut, U polyOut,
                                                      Vertex *v0, Vertex *v1, _Polygon *p0, _Polygon *p1) {
    Vertex *vBuf[2] = {v0, v1};
    _Polygon *pBuf[2] = {p0, p1};
    void *scratch = gpu->saveScratch35();
    Vertex *tmpV = (Vertex *)scratch;
    _Polygon *tmpP = (_Polygon *)((B *)scratch + 6144 * sizeof(Vertex));
    for (int b = 0; b < 2; b++) {
        U vCov = (b == inIdx) ? vtxIn : 0;
        U pCov = (b == inIdx) ? polyIn : 0;
        if (deferred[b].gpu == gpu) {
            Deferred35 d = deferred[b];
            deferred[b].gpu = nullptr;
            if (b != inIdx) {
                gpu->replayPrefix35(d.v, d.ws, vBuf[b], pBuf[b], true);
            } else if (scratch && (d.pv > vCov || d.pre > pCov)) {
                gpu->replayPrefix35(d.v, d.ws, tmpV, tmpP, false);
                if (d.pv > vCov) memcpy(vBuf[b] + vCov, tmpV + vCov, (d.pv - vCov) * sizeof(Vertex));
                if (d.pre > pCov) memcpy(pBuf[b] + pCov, tmpP + pCov, (d.pre - pCov) * sizeof(_Polygon));
            }
            if (d.vEnd > vCov) vCov = d.vEnd;
            if (d.pEnd > pCov) pCov = d.pEnd;
        } else if (b != inIdx) {
            vCov = vtxOut;
            pCov = polyOut;
        }
        if (scratch && pref) {
            for (int i = (int)pref->staleN[b] - 1; i >= 0; i--) {
                StaleEntry35 &h = pref->staleHist[b][i];
                if (h.v && (h.pv > vCov || h.pre > pCov)) {
                    gpu->replayPrefix35(h.v, h.ws, tmpV, tmpP, false);
                    if (h.pv > vCov) {
                        memcpy(vBuf[b] + vCov, tmpV + vCov, (h.pv - vCov) * sizeof(Vertex));
                    }
                    if (h.pre > pCov) {
                        memcpy(pBuf[b] + pCov, tmpP + pCov, (h.pre - pCov) * sizeof(_Polygon));
                    }
                }
                if (h.vEnd > vCov) vCov = h.vEnd;
                if (h.pEnd > pCov) pCov = h.pEnd;
            }
            pref->staleN[b] = 0;
        }
    }
}
static void ensurePolyDecoded(const void *polys) {
    if (deferred[0].gpu && deferred[0].poly == polys) materializeBuf(deferred[0]);
    if (deferred[1].gpu && deferred[1].poly == polys) materializeBuf(deferred[1]);
}
static U deferredPreOf(const void *polys) {
    if (deferred[0].gpu && deferred[0].poly == polys) return deferred[0].pre;
    if (deferred[1].gpu && deferred[1].poly == polys) return deferred[1].pre;
    return 0;
}
static inline bool hasDeferred(const Gpu3D *gpu) { return deferred[0].gpu == gpu || deferred[1].gpu == gpu; }
