// A view owns an exact command prefix, its initial state, referenced
// display lists and the projected tail before the moving polygons.
// Hashes only narrow the search. Each accepted candidate is compared.
#include <cstddef>
extern "C" int r3df_scan_palette;
extern "C" int nds_dlcull, nds_dlquads, nds_geomfold;
#include <new>
#include "../../../video/r3d/v35_view.h"
namespace live35 {
using U = uint32_t;
using H = uint16_t;
using B = uint8_t;
struct View {
    U key, stat;
    B *offset, *tail;
    H n, m, pre, pv, vc, bg, end, input;
};
struct Block {
    H n, m;
    B *start;
};
struct Witness {
    H n, m, flags, ch;
    B *at;
};
struct Pair {
    U a, b;
};
struct Pool {
    View views[256];
    Block blocks[64];
    Witness files[96];
    H map[4096], slots[256];
    H viewHead[512], viewNext[256];
    B blockHead[128], blockNext[64];
    U blockHash[64];
    H dlOff[512];
    U dlNorm[512];
    U normalized[5504];
    B initial[4][864];
    Pair pairs[4096];
    U occupied[128];
    B attrs[64][32];
};
static Pool *mem;
struct Chunk {
    B *p;
    U left;
};
static Chunk chunks[48];
static U nchunk, allocated, nview, nblock, nfile, ninitial, nattr, npair;
static Gpu3D *bank, *during, *owner, *lastPublishedOwner;
static const _Polygon *out;
static const Vertex *verts;
static U count, nv;
static View *pending, *published, *lastPublished;
static bool enabled;
static U round4(U a) { return (a + 3) & ~3u; }
static U nmotion, nextMotion;
static U motion[64][12];
#include "v35_prefix.inc"
static void clear() {
    reset35();
    bank = during = owner = lastPublishedOwner = nullptr;
    out = nullptr;
    verts = nullptr;
    pending = published = lastPublished = nullptr;
    nmotion = nextMotion = 0;
    enabled = false;
}
static U epoch;
static bool current() {
    U now = v35_epoch();
    if (now != epoch) {
        ensureAllDecoded(nullptr);
        bank = owner = lastPublishedOwner = nullptr;
        pending = published = lastPublished = nullptr;
        mem = nullptr;
        nmotion = nextMotion = 0;
        enabled = false;
        nchunk = allocated = nview = nblock = nfile = ninitial = nattr = npair = 0;
        reset35();
        epoch = now;
    }
    return now != 0;
}
static B *reserve(U n) {
    if (n > 512 * 1024 - allocated) return nullptr;
    B *p = (B *)v35_take(n);
    if (p) allocated += n;
    return p;
}
static bool start() {
    if (!mem) {
        B *p = reserve((sizeof(Pool) + 7u) & ~7u);
        if (!p) return false;
        mem = new (p) Pool;
        memset(mem->occupied, 0, sizeof mem->occupied);
        memset(mem->viewHead, 0, sizeof mem->viewHead);
        memset(mem->blockHead, 0, sizeof mem->blockHead);
    }
    return true;
}
static B *add(U n) {
    n = round4(n);
    for (U i = 0; i < nchunk; i++)
        if (chunks[i].left >= n) {
            B *p = chunks[i].p;
            chunks[i].p += n;
            chunks[i].left -= n;
            return p;
        }
    if (nchunk == 48 || n > 163840) return nullptr;
    U bytes = n < 12288 ? 12288 : (n + 7u) & ~7u;
    B *p = reserve(bytes);
    if (!p) return nullptr;
    chunks[nchunk++] = {p + n, bytes - n};
    return p;
}
// The motion gate only decides when to begin constructing proofs. A
// consecutive repeat, regardless of actor motion, leaves the guard off.
static bool active(const B *c, U n, const U *w, U m, const B *counts) {
    if (r3df_scan_palette == 3 || enabled) return true;
    U pos = 0;
    for (U j = 0; j < n && j < 128; j++) {
        if (c[j] == 0x17) {
            if (pos + 12 > m) return false;
            const U *p = w + pos;
            if (nmotion && !memcmp(motion[(nextMotion + 63) & 63], p, 48)) return false;
            for (U k = 0; k < nmotion; k++)
                if (!memcmp(motion[k], p, 48)) {
                    enabled = true;
                    return true;
                }
            memcpy(motion[nextMotion], p, 48);
            nextMotion = (nextMotion + 1) & 63;
            if (nmotion < 64) nmotion++;
            return false;
        }
        pos += counts[c[j]] ? counts[c[j]] : 1;
    }
    return false;
}
static U intern(U id, const B *c, U n, const U *w, U m, U flags, U ch) {
    for (U j = 0; j < nfile; j++) {
        Witness b = mem->files[j];
        if (b.n == n && b.m == m && b.flags == flags && b.ch == ch && !memcmp(b.at, c, n) &&
            !memcmp(b.at + round4(n), w, m * 4))
            return mem->slots[id] = j + 1;
    }
    if (nfile == 96) return 0;
    for (U j = 0; j < n; j++)
        if (!(U(c[j]) - 32u <= 8 || c[j] == 64 || c[j] == 65)) return 0;
    U len = round4(n) + 4 * m;
    B *p = add(len);
    if (!p) return 0;
    mem->files[nfile++] = {(H)n, (H)m, (H)flags, (H)ch, p};
    memcpy(p, c, n);
    memcpy(p + round4(n), w, m * 4);

    return mem->slots[id] = nfile;
}
static U idof(const B *c, const U *wi, U wx, U n, U m, const H *dlOff, const U *dlNorm, U nDl, U di0) {
    U s = n ? (U(c[0]) | (U(c[n >> 1]) << 8) | (U(c[n - 1]) << 16) | (U(c[n >> 2]) << 24)) : 0;
    U h = (n * 2654435761u) ^ (m * 2246822519u) ^ (s * 16777619u);
    U bucket = (h ^ (h >> 16)) & 127;
    for (U idx = mem->blockHead[bucket]; idx; idx = mem->blockNext[idx - 1]) {
        U i = idx - 1;
        Block b = mem->blocks[i];
        if (mem->blockHash[i] == h && b.n == n && b.m == m && !memcmp(c, b.start, n)) return i;
    }
    if (nblock == 64) return 64;
    U len = round4(n) + 4 * m;
    B *p = add(len);
    if (!p) return 64;
    U id = nblock++;
    mem->blocks[id] = {(H)n, (H)m, p};
    mem->blockHash[id] = h;
    mem->blockNext[id] = mem->blockHead[bucket];
    mem->blockHead[bucket] = (B)(id + 1);
    memcpy(p, c, n);
    U *dst = (U *)(void *)(p + round4(n));
    memcpy(dst, wi + wx, 4 * m);
    for (U di = di0; di < nDl && dlOff[di] < wx + m; di++) dst[dlOff[di] - wx] = dlNorm[di];
    return id;
}
static const U *base(Block b) { return (const U *)(const void *)(b.start + round4(b.n)); }
static inline bool eqRange(const U *p, const U *wi, U w, U a, U b, const H *dlOff, const U *dlNorm, U nDl, U &di) {
    while (di < nDl && dlOff[di] < w + b) {
        U pos = dlOff[di] - w;
        if (pos > a && memcmp(p + a, wi + w + a, 4 * (pos - a))) return false;
        if (p[pos] != dlNorm[di]) return false;
        di++;
        a = pos + 1;
    }
    if (b > a && memcmp(p + a, wi + w + a, 4 * (b - a))) return false;
    return true;
}
static __attribute__((noinline)) bool accepts(const View &v, const B *ci, const U *wi, const H *dlOff, const U *dlNorm,
                                              U nDl) {
    const H *r = (const H *)(const void *)(v.offset);
    U c = 0, w = 0, di = 0;
    while (c < v.n) {
        Block b = mem->blocks[*r++];
        U n = *r++;
        if (memcmp(ci + c, b.start, b.n)) return false;
        const U *p = base(b);
        c += b.n;
        U k = 0;
        while (n--) {
            U i = r[0], word = r[1] | ((U)r[2] << 16);
            r += 3;
            if (!eqRange(p, wi, w, k, i, dlOff, dlNorm, nDl, di)) return false;
            U actual = (di < nDl && dlOff[di] == w + i) ? dlNorm[di++] : wi[w + i];
            if (actual != word) return false;
            k = i + 1;
        }
        if (!eqRange(p, wi, w, k, b.m, dlOff, dlNorm, nDl, di)) return false;
        w += b.m;
    }
    return w == v.m;
}
static __attribute__((noinline)) bool admit(View &v, const B *ci, const U *wi, const H *dlOff, const U *dlNorm, U nDl,
                                            const B *counts, U mode) {
    U c = 0, w = 0, depth = 0, written = 0, used = 0, di = 0;
    while (c < v.n) {
        U cx = c, wx = w, di0 = di;
        do {
            U cmd = ci[c], arg = wi[w];
            if (cmd == 16) mode = arg & 3;
            if (cmd == 17) {
                if (mode != 2 || depth) return false;
                depth = 1;
                written = 1;
            }
            if (cmd == 18) {
                if (mode != 2 || depth != 1 || arg != 1) return false;
                depth = 0;
            }
            if (cmd == 19) {
                if (mode != 2 || depth || arg) return false;
                written = 1;
            }
            if (cmd == 20 || cmd == 80) return false;
            c++;
            w += counts[cmd] ? counts[cmd] : 1;
        } while (c < v.n && !(ci[c] == 16 && c + 1 < v.n && ci[c + 1] == 22));
        while (di < nDl && dlOff[di] < w) di++;
        U id = idof(ci + cx, wi, wx, c - cx, w - wx, dlOff, dlNorm, nDl, di0);
        if (id == 64 || used + 2 > 4096) return false;
        const U *p = base(mem->blocks[id]);
        mem->map[used++] = id;
        U pos = used++;
        mem->map[pos] = 0;
        const U *src = wi + wx;
        U nw = w - wx, j = 0, dj = di0;
        while (j < nw) {
            U stop = (dj < di) ? (dlOff[dj] - wx) : nw;
            for (; j < stop; j++) {
                if (p[j] != src[j]) {
                    if (used + 3 > 4096) return false;
                    mem->map[pos]++;
                    mem->map[used++] = j;
                    mem->map[used++] = src[j];
                    mem->map[used++] = src[j] >> 16;
                }
            }
            if (j < nw) {
                U actual = dlNorm[dj++];
                if (p[j] != actual) {
                    if (used + 3 > 4096) return false;
                    mem->map[pos]++;
                    mem->map[used++] = j;
                    mem->map[used++] = actual;
                    mem->map[used++] = actual >> 16;
                }
                j++;
            }
        }
    }
    if (w != v.m || depth || !written) return false;
    v.offset = add(2 * used);
    if (!v.offset) return false;
    memcpy(v.offset, mem->map, 2 * used);
    return true;
}
static View *lookup(const B *ci, const U *wi, U n, U m, const H *dlOff, const U *dlNorm, U nDl, const B *counts,
                    U mode, U stat, U input) {
    U key = 0, di = 0, lim = m < 96 ? m : 96;
    for (U j = 0; j < lim; j++) {
        U word = (di < nDl && dlOff[di] == j) ? dlNorm[di++] : wi[j];
        key = (key * 16777619u) ^ word;
    }
    U bucket = key & 511;
    for (U idx = mem->viewHead[bucket]; idx; idx = mem->viewNext[idx - 1]) {
        View &v = mem->views[idx - 1];
        if (v.input == input && v.key == key && v.stat == stat && v.n == n && v.m == m &&
            accepts(v, ci, wi, dlOff, dlNorm, nDl)) {
            observe35(v);
            return &v;
        }
    }
    if (nview == 256 || !sample35()) return nullptr;
    View &v = mem->views[nview];
    v = {};
    v.key = key;
    v.input = input;
    v.stat = stat;
    v.n = n;
    v.m = m;

    if (!admit(v, ci, wi, dlOff, dlNorm, nDl, counts, mode)) return nullptr;
    U id = nview++;
    mem->viewNext[id] = mem->viewHead[bucket];
    mem->viewHead[bucket] = (H)(id + 1);
    observe35(v);
    return &v;
}
// Exact projected records. The pair table also serves as its own
// admission index. Probes never use a hash as an equality check.
static U pairid(U a, U b) {
    U i = ((a * 2654435761U) ^ (b * 2246822519U)) >> 20;
    for (U n = 0; n < 4096; n++, i = (i + 1) & 4095) {
        U bit = 1u << (i & 31);
        Pair &p = mem->pairs[i];
        if (!(mem->occupied[i >> 5] & bit)) {
            if (npair >= 3600) break;
            mem->occupied[i >> 5] |= bit;
            p = {a, b};
            npair++;
            return i;
        }
        if (p.a == a && p.b == b) return i;
    }
    return 4096;
}
static U attrid(const _Polygon *poly) {
    _Polygon copy = *poly;
    copy.vertices = 0;
    for (U j = 0; j < nattr; j++)
        if (!memcmp(mem->attrs[j], &copy, 32)) return j;
    if (nattr == 64) return 64;
    memcpy(mem->attrs[nattr], &copy, 32);
    return nattr++;
}
static bool checktail(View &v, U begin, U bg, U last) {
    static_assert(sizeof(Vertex) == 24 && sizeof(_Polygon) == 32, "layout");
    U size = 4 * (bg - begin) + 6 * (last - v.pv);
    if (!v.bg) {
        if (size > sizeof mem->normalized) return false;
        H *q = reinterpret_cast<H *>(mem->normalized);
        for (U j = begin; j < bg; j++) {
            U attr = attrid(out + j);
            if (attr >= 64) return false;
            *q++ = attr;
            *q++ = out[j].vertices;
        }
        for (U j = v.pv; j < last; j++) {
            const Vertex &t = verts[j];
            if ((U)t.x > 255 || (U)t.y > 255) return false;
            U zw = pairid(t.z, t.w), st = pairid(H(t.s) | (U(H(t.t)) << 16), t.color);
            if ((zw | st) >= 4096) return false;
            *q++ = t.x | (t.y << 8);
            *q++ = zw;
            *q++ = st;
        }
        B *p = add(size);
        if (!p) return false;
        memcpy(p, mem->normalized, size);
        v.bg = bg;
        v.end = last;
        v.tail = p;
    } else {
        if (last != v.end) return false;
        const H *q = (const H *)(const void *)v.tail;
        for (U j = begin; j < bg; j++, q += 2) {
            _Polygon tmp = out[j];
            if (tmp.vertices != q[1]) return false;
            tmp.vertices = 0;
            if (memcmp(mem->attrs[q[0]], &tmp, 32)) return false;
        }
        for (U j = v.pv; j < last; j++, q += 3) {
            const Vertex &t = verts[j];
            if (t.x != (q[0] & 255) || t.y != (q[0] >> 8)) return false;
            const Pair &z = mem->pairs[q[1]];
            const Pair &s = mem->pairs[q[2]];
            if (z.a != U(t.z) || z.b != U(t.w) || s.a != (H(t.s) | (U(H(t.t)) << 16)) || s.b != t.color)
                return false;
        }
    }
    return true;
}
// Pointers and lengths originate together in the finished swap. Even if
// rendering is deferred, an intervening swap or reload revokes ownership.
static U identify(const void *polys, U bg) {
    if (!published || !owner || polys != out || out != owner->polygonsOut || verts != owner->verticesOut ||
        count != owner->polygonCountOut || nv != owner->vertexCountOut || bg > count || !bg)
        return 0;
    View &v = *published;
    if (v.bg && v.bg != bg) return 0;
    // Vertices before processCount have been projected. Remaining prefix
    // vertices are checked explicitly with the live background tail.
    U begin = bg < v.pre ? bg : v.pre;
    if (bg < v.pre) ensurePolyDecoded(polys);
    U last = v.vc;
    // Include pending vertices at the cut through the original prefix end.
    if (nv < last) return 0;
    for (U j = begin; j < bg; j++) {
        U limit = out[j].vertices + out[j].size;
        if (limit > nv) return 0;
        if (last < limit) last = limit;
    }
    if (!checktail(v, begin, bg, last)) return 0;
    return 1 + (&v - mem->views);
}
} // namespace live35
extern "C" unsigned v35_key(const void *polys, unsigned bg) {
    if (r3df_scan_palette < 3 || r3df_scan_palette > 4 || !live35::current()) return 0;
    return live35::identify(polys, bg);
}
extern "C" void v35_ensure_decoded(const void *polys) { live35::ensurePolyDecoded(polys); }
extern "C" unsigned v35_deferred_pre(const void *polys) { return live35::deferredPreOf(polys); }
