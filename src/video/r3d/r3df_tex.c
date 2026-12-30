/* r3df: the decoded-texture cache (DEVNOTES "3D rasteriser fast mode (r3df)", "Texture cache").
 * An entry is keyed by the polygon's texture parameters (address, format, size, colour 0 transparency) and palette
 * address. It holds the texels decoded exactly as Gpu3DRenderer::readTexture reads them (gpu_3d_renderer.cpp
 * readTexture: the same RGBA6 values, NooDS's 4x4 blends included), as 8-bit indices into a 256-word RGBA6 table
 * (every palette format; 4x4 with at most 256 distinct colours) or as RGBA6 words (direct colour, 4x4 with more).
 * Invalidation rule: the first time an entry is used in a frame, a 32-bit hash of its source bytes (texel data,
 * the 4x4 block words, the palette range it read) is recomputed through the current slot mapping and compared
 * with the hash taken at decode; a mismatch re-decodes. So the output is a function of the VRAM contents at the
 * batch, whatever was cached before (up to a hash collision), which keeps state loads and frameskip deterministic.
 * Memory: one arena allocated at open; when a frame's textures do not fit, the arena is emptied and the frame's
 * textures decoded again; textures that still do not fit (or are larger than R3DF_TEX_MAX texels) are read from
 * VRAM per texel by the generic kernel. */
#include "r3df_int.h"
#include <stdlib.h>
#include <string.h>

#define R3DF_TEX_HASH 1024


static uint8_t *arena;
static uint32_t arenaSize, arenaUsed;
static r3df_tex entries[R3DF_TEX_ENTRIES];
static int nEntries;
#ifdef V35_LIVE
/* Decoded entries are append-only until invalidate. Retiring one only
 * changes k0. Canonicalize repeats by exact index plane and reachable
 * palette, so an animation that returns to a past image can hit again. */
const r3df_tex *const strip_tex_entries = entries;
uint16_t strip_tex_ids[R3DF_TEX_ENTRIES];
int strip_tex_dirty = 1;

static void strip_tex_register(const r3df_tex *e) {
    uint32_t n = (e->k2 & 65535u) * (e->k2 >> 16);
    for (int i = 0; i < nEntries; i++) {
        const r3df_tex *p = entries + i;
        if (p->kind == R3DF_TEX_IDX8 && p->k2 == e->k2 && p->lutN == e->lutN &&
            !memcmp(p->lut, e->lut, 4u * e->lutN) && !memcmp(p->data, e->data, n)) {
            strip_tex_ids[nEntries] = strip_tex_ids[i];
            return;
        }
    }
    strip_tex_ids[nEntries] = (uint16_t)nEntries;
}
#endif
static int16_t table[R3DF_TEX_HASH];
static uint32_t curFrame = 1;
static int resetThisFrame;
static const r3df_out *lastOutput;

int r3df_open(uint32_t bytes) {
    if (arena) return 0;
    arena = (uint8_t *)malloc(bytes);
    if (!arena) return -1;
    arenaSize = bytes;
    r3df_st.arenaSize = bytes;
    r3df_invalidate();
    return 0;
}
void r3df_close(void) {
#ifdef V35_LIVE
    strip_tex_dirty = 1;
#endif
    lastOutput = NULL;
    free(arena);
    arena = 0;
    arenaSize = arenaUsed = 0;
    nEntries = 0;
    r3df_vram.banks = NULL;
    r3df_vram.gen = NULL;
    r3df_ml.src = NULL;
}
int r3df_ready(void) { return arena != 0; }
const void *r3df_arena_at(uint32_t *bytes) { *bytes = arenaSize; return arena; }

void r3df_invalidate(void) {
#ifdef V35_LIVE
    strip_tex_dirty = 1;
#endif
    lastOutput = NULL;
    arenaUsed = 0;
    nEntries = 0;
    memset(table, 0xFF, sizeof(table));
    r3df_ml.src = NULL;
}

/* ---- VRAM access as getTexture / getPalette (slot = address >> 17 / >> 14; out-of-range slots read as unmapped) */
static inline const uint8_t *r3df_tex_ptr(const r3d_ctx *c, uint32_t a) {
    uint32_t s = a >> 17;
    if (s >= 4 || !c->tex3D[s]) return 0;
    return c->tex3D[s] + (a & 0x1FFFF);
}
static inline const uint8_t *r3df_pal_ptr(const r3d_ctx *c, uint32_t a) {
    uint32_t s = a >> 14;
    if (s >= 6 || !c->pal3D[s]) return 0;
    return c->pal3D[s] + (a & 0x3FFF);
}
#define U16AT(p, i) (*(const uint16_t *)((const uint8_t *)(p) + (i)))

static inline uint32_t rgba5to6(uint32_t color) {
    uint32_t r = ((color >> 0) & 0x1F) * 2; if (r > 0) r++;
    uint32_t g = ((color >> 5) & 0x1F) * 2; if (g > 0) g++;
    uint32_t b = ((color >> 10) & 0x1F) * 2; if (b > 0) b++;
    uint32_t a = ((color >> 15) & 0x1F) * 2; if (a > 0) a++;
    return (a << 18) | (b << 12) | (g << 6) | r;
}
static inline uint32_t r3df_ichs(uint32_t v1, uint32_t v2, uint32_t x, uint32_t sh) {
    if (v1 <= v2) return v1 + (((v2 - v1) * x) >> sh);
    return v2 + (((v1 - v2) * ((1u << sh) - x)) >> sh);
}
static inline uint32_t r3df_icolor_s(uint32_t c1, uint32_t c2, uint32_t x, uint32_t sh) {
    uint32_t r = r3df_ichs((c1 >> 0) & 0x3F, (c2 >> 0) & 0x3F, x, sh);
    uint32_t g = r3df_ichs((c1 >> 6) & 0x3F, (c2 >> 6) & 0x3F, x, sh);
    uint32_t b = r3df_ichs((c1 >> 12) & 0x3F, (c2 >> 12) & 0x3F, x, sh);
    uint32_t a1 = (c1 >> 18) & 0x3F, a2 = (c2 >> 18) & 0x3F;
    return ((a1 > a2 ? a1 : a2) << 18) | (b << 12) | (g << 6) | r;
}

/* the 4x4 block's four colours (readTexture case 5) */
static void r3df_block_colors(const uint8_t *pal, const uint8_t *pal4, uint32_t palBase, uint32_t out[4]) {
    if (!((uintptr_t)pal | (uintptr_t)pal4)) { out[0] = out[1] = out[2] = out[3] = 0; return; }
    uintptr_t u0 = (uintptr_t)pal, u4 = (uintptr_t)pal4, k0 = R3DF_NZ_MASK(u0), k4 = R3DF_NZ_MASK(u4); const uint8_t *p0 = (const uint8_t *)(u0 | ((uintptr_t)r3df_zero2 & ~k0)), *p4 = (const uint8_t *)(u4 | ((uintptr_t)r3df_zero2 & ~k4)); uint32_t m0 = (uint32_t)k0, m4 = (uint32_t)k4, c0 = rgba5to6((0x1F << 15) | U16AT(p0, 0)) & m0, c1 = rgba5to6((0x1F << 15) | U16AT(p0, 2)) & m0;
    out[0] = c0; out[1] = c1;
    switch ((palBase & 0xC000) >> 14) {
    case 0: out[2] = rgba5to6((0x1F << 15) | U16AT(p4, 0)) & m4; out[3] = 0; break;
    case 1: out[2] = r3df_icolor_s(c0, c1, 1, 1); out[3] = 0; break;
    case 2: out[2] = rgba5to6((0x1F << 15) | U16AT(p4, 0)) & m4; out[3] = rgba5to6((0x1F << 15) | U16AT(p4, 2)) & m4; break;
    default: out[2] = r3df_icolor_s(c0, c1, 3, 3); out[3] = r3df_icolor_s(c0, c1, 5, 3); break;
    }
}
static inline uint32_t r3df_tex4x4_index_addr(uint32_t textureAddr) {
    return 0x20000 + (textureAddr % 0x20000) / 2 + ((textureAddr / 0x20000 == 2) ? 0x10000 : 0);
}

/* readTexture, exact, s/t already wrapped by the caller or not (this applies the polygon's wrap rules) */
uint32_t r3df_tex_read_vram(const r3d_ctx *c, const r3d_poly *p, int s, int t) {
    if (p->repeatS) { if (p->flipS && (s & p->sizeS)) s = -1 - s; s &= p->sizeS - 1; }
    else if (s < 0) s = 0;
    else if (s >= p->sizeS) s = p->sizeS - 1;
    if (p->repeatT) { if (p->flipT && (t & p->sizeT)) t = -1 - t; t &= p->sizeT - 1; }
    else if (t < 0) t = 0;
    else if (t >= p->sizeT) t = p->sizeT - 1;
    const uint8_t *d, *pal;
    switch (p->textureFmt) {
    case 1:
        if (!(d = r3df_tex_ptr(c, p->textureAddr + (t * p->sizeS + s)))) return 0;
        if (!(pal = r3df_pal_ptr(c, p->paletteAddr + (*d & 0x1F) * 2))) return 0;
        return rgba5to6((((*d >> 5) * 4 + (*d >> 5) / 2) << 15) | (U16AT(pal, 0) & 0x7FFF));
    case 2: {
        if (!(d = r3df_tex_ptr(c, p->textureAddr + (t * p->sizeS + s) / 4))) return 0;
        uint32_t i = (*d >> ((s % 4) * 2)) & 3;
        if (p->transparent0 && i == 0) return 0;
        if (!(pal = r3df_pal_ptr(c, p->paletteAddr + i * 2))) return 0;
        return rgba5to6((0x1F << 15) | U16AT(pal, 0));
    }
    case 3: {
        if (!(d = r3df_tex_ptr(c, p->textureAddr + (t * p->sizeS + s) / 2))) return 0;
        uint32_t i = (*d >> ((s % 2) * 4)) & 15;
        if (p->transparent0 && i == 0) return 0;
        if (!(pal = r3df_pal_ptr(c, p->paletteAddr + i * 2))) return 0;
        return rgba5to6((0x1F << 15) | U16AT(pal, 0));
    }
    case 4: {
        if (!(d = r3df_tex_ptr(c, p->textureAddr + (t * p->sizeS + s)))) return 0;
        uint32_t i = *d;
        if (p->transparent0 && i == 0) return 0;
        if (!(pal = r3df_pal_ptr(c, p->paletteAddr + i * 2))) return 0;
        return rgba5to6((0x1F << 15) | U16AT(pal, 0));
    }
    case 5: {
        int tile = (t / 4) * (p->sizeS / 4) + (s / 4);
        if (!(d = r3df_tex_ptr(c, p->textureAddr + (tile * 4 + t % 4)))) return 0;
        uint32_t i = (*d >> ((s % 4) * 2)) & 3;
        const uint8_t *w = r3df_tex_at(c, r3df_tex4x4_index_addr(p->textureAddr) + tile * 2);
        if (!w) return 0;
        uint32_t palBase = U16AT(w, 0), col[4], pa = p->paletteAddr + (palBase & 0x3FFF) * 4;
        r3df_block_colors(r3df_pal_ptr(c, pa), r3df_pal_at(c, pa + 4), palBase, col);
        if (!((uintptr_t)r3df_pal_at(c, pa) | (uintptr_t)r3df_pal_at(c, pa + 4)) || !c->pal3D) return 0;
        return col[i];
    }
    case 6:
        if (!(d = r3df_tex_ptr(c, p->textureAddr + (t * p->sizeS + s)))) return 0;
        if (!(pal = r3df_pal_ptr(c, p->paletteAddr + (*d & 7) * 2))) return 0;
        return rgba5to6(((*d >> 3) << 15) | (U16AT(pal, 0) & 0x7FFF));
    default: {
        if (!(d = r3df_tex_ptr(c, p->textureAddr + (t * p->sizeS + s) * 2))) return 0;
        uint32_t col = U16AT(d, 0);
        return rgba5to6(((col & 0x8000) ? (0x1Fu << 15) : 0) | col);
    }
    }
}

/* ---- source hashing: two 32-bit lanes over the words of the byte ranges the texture reads ---- */
typedef struct { uint32_t a, b; } hst;
static inline uint32_t r3df_rotl(uint32_t x, int r) { return (x << r) | (x >> (32 - r)); }
static void r3df_hash_words(hst *h, const uint32_t *p, uint32_t n) {
    uint32_t a = h->a, b = h->b;
    for (; n >= 4; n -= 4, p += 4) {
        a += p[0]; b = r3df_rotl(b ^ p[1], 5); a = r3df_rotl(a, 3) ^ p[2]; b += p[3];
    }
    for (; n; n--, p++) { a = r3df_rotl(a + *p, 7); b ^= a; }
    h->a = a; h->b = b;
}
/* bytes [addr, addr + len) of texture space through the slots (len a multiple of 4; addr 4-aligned) */
static void r3df_hash_tex_range(const r3d_ctx *c, hst *h, uint32_t addr, uint32_t len) {
    while (len) {
        uint32_t s = addr >> 17, room = 0x20000 - (addr & 0x1FFFF), n = len < room ? len : room;
        const uint8_t *p = s < 4 ? c->tex3D[s] : 0;
        if (p) r3df_hash_words(h, (const uint32_t *)(p + (addr & 0x1FFFF)), n >> 2);
        else { h->a = r3df_rotl(h->a, 11) ^ 0x5A5A5A5Au; h->b += n; }
        r3df_st.texBytesHashed += n;
        addr += n; len -= n;
    }
}
/* palette bytes [addr, addr + len) through the 16 KB palette slots (never reading past a slot) */
static void r3df_hash_pal_range(const r3d_ctx *c, hst *h, uint32_t addr, uint32_t len) {
    const uint8_t *p = r3df_pal_ptr(c, addr & ~3u);
    len = (len + (addr & 3) + 3) & ~3u;
    if ((uintptr_t)p | (uintptr_t)r3df_pal_at(c, (addr & ~3u) + len - 4)) r3df_hash_pal_words(c, &h->a, &h->b, addr & ~3u, len >> 2);
    else { h->a = r3df_rotl(h->a, 13) ^ 0xA5A5A5A5u; h->b += len; }
    r3df_st.texBytesHashed += len;
}

static uint32_t r3df_tex_bytes(const r3d_poly *p) {
    static const uint8_t bpp[8] = { 0, 8, 2, 4, 8, 2, 8, 16 };
    return (uint32_t)p->sizeS * p->sizeT * bpp[p->textureFmt] / 8;
}
static const uint16_t palCount[8] = { 0, 32, 4, 16, 256, 0, 8, 0 };

static uint32_t r3df_source_hash(const r3d_ctx *c, const r3d_poly *p, const r3df_tex *e) {
    hst h = { 0x811C9DC5u, 0x9E3779B9u };
    uint32_t len = r3df_tex_bytes(p);
    r3df_hash_tex_range(c, &h, p->textureAddr & ~3u, (len + 3) & ~3u);
    if (p->textureFmt == 5) {
        r3df_hash_tex_range(c, &h, r3df_tex4x4_index_addr(p->textureAddr) & ~3u, ((len / 2) + 3) & ~3u);
        /* the 8 palette bytes of every set the blocks use (aligned on 4: palette words are 4-byte aligned) */
        uint32_t a = h.a, b = h.b;
        for (uint32_t k = 0; k < e->nsets; k++) {
            uint32_t pa = p->paletteAddr + (e->sets[k] & 0x3FFFu) * 4; uintptr_t u0, u1;
            if (r3df_pal_pair(c, pa, &u0, &u1)) { uintptr_t k0 = R3DF_NZ_MASK(u0), k1 = R3DF_NZ_MASK(u1); uint32_t v0 = *(const uint32_t *)(u0 | ((uintptr_t)r3df_zero2 & ~k0)), v1 = *(const uint32_t *)(u1 | ((uintptr_t)r3df_zero2 & ~k1)); a += v0 & (uint32_t)k0; b = r3df_rotl(b ^ (v1 & (uint32_t)k1) ^ ((uint32_t)~k0 & 1u) ^ ((uint32_t)~k1 & 2u), 5); }
            else { a = r3df_rotl(a, 9) ^ 0x3C3C3C3Cu; }
        }
        h.a = a; h.b = b;
        r3df_st.texBytesHashed += e->nsets * 8u;
    }
    else if (palCount[p->textureFmt]) {
        r3df_hash_pal_range(c, &h, p->paletteAddr, palCount[p->textureFmt] * 2u);
    }
    /* the mapping itself: an unmapped slot hashes as a constant above, a remapped one by its bytes */
    return h.a ^ r3df_rotl(h.b, 16) ^ (h.b >> 3);
}

static void *r3df_arena_alloc(uint32_t n) {
    n = (n + 7) & ~7u;
    if (arenaUsed + n > arenaSize) return 0;
    void *p = arena + arenaUsed;
    arenaUsed += n;
    if (arenaUsed > r3df_st.arenaPeak) r3df_st.arenaPeak = arenaUsed;
    return p;
}

static inline int r3df_ilog2(uint32_t v) { int l = 0; while ((1u << l) < v) l++; return l; }

/* The decoders' hash table: the 4x4 blocks' palette sets, or a texture's distinct colours (r3df_index_colours). */
static uint32_t texScratch[R3DF_TEX_SETS];
_Static_assert(sizeof(texScratch) == R3DF_TEX_SETS * 2 * sizeof(int16_t) && R3DF_TEX_SETS == 4096, "texScratch");
#define R3DF_TEX_COLOURS 2048 /* a table of more words than this does not stay in the 8 KB data cache */

/* A texture without a palette as an indexed one: the kernels in assembler and the packed scan read 8 or 16-bit
 * indices only, and RGBA6 words went to r3df_k_generic, 240 cycles a pixel (54 of jamclown's 103 ms a frame). Drawn
 * textures have few colours (17 to 423 in the games and homebrew looked at): up to 256 make 8-bit indices, a quarter
 * of the memory, up to R3DF_TEX_COLOURS 16-bit ones. src: direct colour in VRAM, or NULL for the RGBA6 words at o.
 * n texels. The 16-bit indices go to o's start (over the words: index i lands on one that has been read), the table
 * behind them, or behind the words until those are read; R3DF_TEX_ROOM bytes hold it all. Returns the bytes used, or 0
 * with more colours: o is then to be decoded (again), nothing in e is set. A texel of alpha 0 is never drawn, so all of
 * them are one entry. */
#define R3DF_TEX_MOST(n) ((n) / 2 <= 256 ? 256 : (n) / 2 < R3DF_TEX_COLOURS ? (n) / 2 : R3DF_TEX_COLOURS)
#define R3DF_TEX_ROOM(n, words) ((n) * ((words) ? 4 : 2) + ((words) || (n) * 2 < R3DF_TEX_MOST(n) * 4 ? R3DF_TEX_MOST(n) * 4 : (n) * 2))
R3DF_PALEXTX static uint32_t r3df_index_colours(r3df_tex *e, uint32_t *o, const uint16_t *src, uint32_t n) {
    uint16_t *const w = (uint16_t *)(void *)o;
    uint32_t *const lut = src ? (uint32_t *)(void *)(w + n) : o + n;
    const uint32_t most = R3DF_TEX_MOST(n);
    uint32_t ncol = 0, opaque = 0xFC0000, last = 0xFFFFFFFF, id = 0;
    memset(texScratch, 0, sizeof(texScratch));
    for (uint32_t i = 0; i < n; i++) {
        uint32_t v = src ? src[i] : o[i];
        if (!(v & (src ? 0x8000u : 0xFC0000u))) v = 0;
        if (v != last) {
            uint32_t h = (v * 0x9E3779B1u) >> 20;
            last = v;
            if (src) v = v ? rgba5to6((0x1F << 15) | v) : 0;
            for (;; h = (h + 1) & (R3DF_TEX_SETS - 1)) { /* (the entry's number plus one; 0: free) */
                if (!texScratch[h]) {
                    if (ncol == most) return 0;
                    lut[ncol] = v; opaque &= v;
                    texScratch[h] = ++ncol;
                }
                id = texScratch[h] - 1;
                if (lut[id] == v) break;
            }
        }
        w[i] = (uint16_t)id;
    }
    e->opaque = opaque == 0xFC0000;
    if (ncol > 256) {
        memmove(w + n, lut, ncol * 4);
        e->kind = R3DF_TEX_IDX16; e->data = w; e->lut = (uint32_t *)(void *)(w + n); e->lutN = 0;
        return n * 2 + ncol * 4;
    }
    uint8_t *const b = (uint8_t *)o;
    for (uint32_t i = 0; i < n; i++) b[i] = (uint8_t)w[i];
    uint32_t *const lut8 = (uint32_t *)(void *)(b + n);
    memmove(lut8, lut, ncol * 4);
    memset(lut8 + ncol, 0, (256 - ncol) * 4);
    e->kind = R3DF_TEX_IDX8; e->data = b; e->lut = lut8; e->lutN = (uint16_t)ncol;
    return n + 1024;
}

/* decode into e (storage already chosen); returns 0 when the storage could not be allocated. Not in line in r3df_tex_get,
 * which runs for every material of a frame and would lie around its 6 KB */
static __attribute__((noinline)) int r3df_decode(const r3d_ctx *c, const r3d_poly *p, r3df_tex *e) {
    uint32_t W = p->sizeS, H = p->sizeT, n = W * H, fmt = p->textureFmt;
    uint32_t len = r3df_tex_bytes(p);
    const uint8_t *src = r3df_tex_ptr(c, p->textureAddr);
    int oneSlot = src && ((p->textureAddr >> 17) == ((p->textureAddr + len - 1) >> 17));
    e->palLo = e->palHi = 0;
    e->nsets = 0; e->sets = 0;
    r3df_st.texBytesDecoded += len;
    if (fmt == 7 || !oneSlot) {
        /* direct colour, or a texture across slots / unmapped: indexed by its colours (r3df_index_colours). With too
         * many of them RGBA6 words, texel by texel through readTexture */
        const uint16_t *s16 = fmt == 7 && oneSlot ? (const uint16_t *)src : 0;
        uint32_t *o = (uint32_t *)r3df_arena_alloc(R3DF_TEX_ROOM(n, !s16));
        if (!o) return 0;
        uint32_t used = s16 ? r3df_index_colours(e, o, s16, n) : 0;
        if (!used) {
            r3d_poly q = *p;
            q.repeatS = q.repeatT = 0;
            for (int again = 0; !used; again = 1) {
                if (s16) for (uint32_t i = 0; i < n; i++) { uint32_t col = s16[i]; o[i] = rgba5to6(((col & 0x8000) ? (0x1Fu << 15) : 0) | col); }
                else for (uint32_t t = 0; t < H; t++)
                    for (uint32_t s = 0; s < W; s++) o[t * W + s] = r3df_tex_read_vram(c, &q, (int)s, (int)t);
                if (s16 || again) { e->kind = R3DF_TEX_RAW32; e->data = o; e->lut = 0; used = n * 4; }
                else used = r3df_index_colours(e, o, 0, n);
            }
        }
        arenaUsed = (uint32_t)((uint8_t *)o - arena) + ((used + 7) & ~7u); /* (what the texture did not need goes back) */
        return 1;
    }
    if (fmt == 5) {
        /* 4x4: the blocks' palette words deduplicated into sets of four colours; texel = set * 4 + index, 8-bit
         * when there are at most 64 sets, else 16-bit, and the table holds every set's four RGBA6 colours */
        const uint8_t *wd = r3df_tex_ptr(c, r3df_tex4x4_index_addr(p->textureAddr));
        uint32_t nb = (W / 4) * (H / 4), bw = W / 4;
        int16_t *const hval = (int16_t *)(void *)texScratch; /* a slot's set (its key: the set's word); sizes: r3df_int.h */
        static uint16_t setOf[R3DF_TEX_SETS];  /* per block */
        static uint16_t setWord[R3DF_TEX_SETS];
        if (nb > R3DF_TEX_SETS) return 0;
        memset(hval, 0xFF, sizeof(texScratch));
        int nsets = 0;
        uint32_t lo = 0xFFFFFFFFu, hi = 0;
        for (uint32_t b = 0; b < nb; b++) {
            uint32_t pw = wd ? U16AT(wd, b * 2) : 0;
            uint32_t h = ((pw * 0x9E37u) >> 5) & (R3DF_TEX_SETS * 2 - 1);
            while (hval[h] >= 0 && setWord[hval[h]] != pw) h = (h + 1) & (R3DF_TEX_SETS * 2 - 1);
            if (hval[h] < 0) {
                if (nsets == R3DF_TEX_SETS) return 0; /* (cannot happen: nb sets at most) */
                hval[h] = (int16_t)nsets; setWord[nsets++] = (uint16_t)pw;
            }
            setOf[b] = (uint16_t)hval[h];
        }
        /* the sets' colours (into a scratch table first: their count decides the storage) */
        static uint32_t setCol[R3DF_TEX_SETS * 4];
        for (int k = 0; k < nsets; k++) {
            uint32_t pw = setWord[k], off = (pw & 0x3FFF) * 4;
            const uint8_t *pal = wd ? r3df_pal_ptr(c, p->paletteAddr + off) : 0, *pal4 = (const uint8_t *)((uintptr_t)r3df_pal_at(c, p->paletteAddr + off + 4) & R3DF_NZ_MASK(wd));
            r3df_block_colors(pal, pal4, pw, setCol + k * 4);
            if (pal) { if (off < lo) lo = off; if (off + 8 > hi) hi = off + 8; }
        }
        /* more than 64 sets: at most 256 distinct colours still fit 8-bit indices (texel = remap[set * 4 + i]) */
        uint8_t *remap = (uint8_t *)hval; /* (the sets' hash is done with, and as large: R3DF_TEX_SETS * 4) */
        static uint32_t ckey[1024]; static int16_t cval[1024]; /* (256 colours at most) */
        int wide = 0, ncol = 0;
        if (nsets > 64) {
            memset(cval, 0xFF, sizeof(cval));
            for (int k = 0; k < nsets * 4 && !wide; k++) {
                uint32_t v = setCol[k], h = ((v * 0x9E3779B1u) >> 22) & 1023;
                while (cval[h] >= 0 && ckey[h] != v) h = (h + 1) & 1023;
                if (cval[h] < 0) {
                    if (ncol == 256) { wide = 1; break; }
                    ckey[h] = v; cval[h] = (int16_t)ncol++;
                }
                remap[k] = (uint8_t)cval[h];
            }
        }
        else for (int k = 0; k < nsets * 4; k++) remap[k] = (uint8_t)k;
        uint32_t lutN = wide ? (uint32_t)nsets * 4 : 256;
        uint8_t *o = (uint8_t *)r3df_arena_alloc(n * (wide ? 2 : 1) + lutN * 4 + (uint32_t)nsets * 2);
        if (!o) return 0;
        uint32_t *lut = (uint32_t *)(o + n * (wide ? 2 : 1));
        uint16_t *sw = (uint16_t *)(lut + lutN);
        memcpy(sw, setWord, (size_t)nsets * 2);
        e->sets = sw; e->nsets = (uint16_t)nsets;
        if (wide) memcpy(lut, setCol, (size_t)nsets * 16);
        else {
            for (uint32_t k = 0; k < 256; k++) lut[k] = 0;
            for (int k = 0; k < nsets * 4; k++) lut[remap[k]] = setCol[k];
        }
        for (uint32_t by = 0; by < H / 4; by++) {
            for (uint32_t bx = 0; bx < bw; bx++) {
                uint32_t b = by * bw + bx, base = (uint32_t)setOf[b] * 4;
                const uint8_t *blk = src + b * 4;
                for (int r = 0; r < 4; r++) {
                    uint32_t bits = blk[r], i = (by * 4 + r) * W + bx * 4;
                    if (wide) {
                        uint16_t *row = (uint16_t *)o + i;
                        row[0] = (uint16_t)(base + (bits & 3)); row[1] = (uint16_t)(base + ((bits >> 2) & 3));
                        row[2] = (uint16_t)(base + ((bits >> 4) & 3)); row[3] = (uint16_t)(base + (bits >> 6));
                    }
                    else {
                        uint8_t *row = o + i;
                        row[0] = remap[base + (bits & 3)]; row[1] = remap[base + ((bits >> 2) & 3)];
                        row[2] = remap[base + ((bits >> 4) & 3)]; row[3] = remap[base + (bits >> 6)];
                    }
                }
            }
        }
        if (lo < hi) { e->palLo = lo; e->palHi = hi; }
        e->kind = wide ? R3DF_TEX_IDX16 : R3DF_TEX_IDX8; e->data = o; e->lut = lut;
        e->lutN = wide ? 0 : (uint16_t)(nsets > 64 ? ncol : nsets * 4);
        {
            uint32_t allOp = 0xFC0000u;
            for (int k = 0; k < nsets * 4; k++) allOp &= setCol[k];
            e->opaque = (allOp == 0xFC0000u) ? 1 : 0;
        }
        if (wide) r3df_st.texOverflow++;
        return 1;
    }
    /* palette formats: the indices as bytes, the table from the palette */
    uint8_t *o = (uint8_t *)r3df_arena_alloc(n + 1024);
    if (!o) return 0;
    uint32_t *lut = (uint32_t *)(o + ((n + 3) & ~3u));
    const uint8_t *pal = r3df_pal_ptr(c, p->paletteAddr);
    e->kind = R3DF_TEX_IDX8; e->data = o; e->lut = lut;
    e->opaque = 0;
    switch (fmt) {
    case 1:
        e->lutN = 256;
        for (uint32_t b = 0; b < 256; b++) { const uint8_t *pe = r3df_pal_at(c, p->paletteAddr + (b & 0x1F) * 2);
            lut[b] = __builtin_expect(pe != 0, 1) ? rgba5to6((((b >> 5) * 4 + (b >> 5) / 2) << 15) | (U16AT(pe, 0) & 0x7FFF)) : 0; }
        memcpy(o, src, n);
        break;
    case 6:
        e->lutN = 256;
        for (uint32_t b = 0; b < 256; b++) { const uint8_t *pe = r3df_pal_at(c, p->paletteAddr + (b & 7) * 2);
            lut[b] = __builtin_expect(pe != 0, 1) ? rgba5to6(((b >> 3) << 15) | (U16AT(pe, 0) & 0x7FFF)) : 0; }
        memcpy(o, src, n);
        break;
    case 2:
        e->lutN = 4;
        for (uint32_t b = 0; b < 256; b++) lut[b] = 0;
        for (uint32_t b = 0; b < 4; b++) { const uint8_t *pe = r3df_pal_at(c, p->paletteAddr + b * 2); lut[b] = (__builtin_expect(pe != 0, 1) && !(p->transparent0 && b == 0)) ? rgba5to6((0x1F << 15) | U16AT(pe, 0)) : 0; }
        e->opaque = ((R3DF_NZ_MASK(pal) & R3DF_NZ_MASK(r3df_pal_at(c, p->paletteAddr + 6))) && !p->transparent0) ? 1 : 0;
        for (uint32_t i = 0; i < n / 4; i++) {
            uint32_t v = src[i];
            o[i * 4] = v & 3; o[i * 4 + 1] = (v >> 2) & 3; o[i * 4 + 2] = (v >> 4) & 3; o[i * 4 + 3] = v >> 6;
        }
        break;
    case 3:
        e->lutN = 16;
        for (uint32_t b = 0; b < 256; b++) lut[b] = 0;
        for (uint32_t b = 0; b < 16; b++) { const uint8_t *pe = r3df_pal_at(c, p->paletteAddr + b * 2); lut[b] = (__builtin_expect(pe != 0, 1) && !(p->transparent0 && b == 0)) ? rgba5to6((0x1F << 15) | U16AT(pe, 0)) : 0; }
        e->opaque = ((R3DF_NZ_MASK(pal) & R3DF_NZ_MASK(r3df_pal_at(c, p->paletteAddr + 30))) && !p->transparent0) ? 1 : 0;
        for (uint32_t i = 0; i < n / 2; i++) { uint32_t v = src[i]; o[i * 2] = v & 15; o[i * 2 + 1] = v >> 4; }
        break;
    default: /* 4 */
        e->lutN = 256;
        for (uint32_t b = 0; b < 256; b++) { const uint8_t *pe = r3df_pal_at(c, p->paletteAddr + b * 2); lut[b] = (__builtin_expect(pe != 0, 1) && !(p->transparent0 && b == 0)) ? rgba5to6((0x1F << 15) | U16AT(pe, 0)) : 0; }
        e->opaque = ((R3DF_NZ_MASK(pal) & R3DF_NZ_MASK(r3df_pal_at(c, p->paletteAddr + 510))) && !p->transparent0) ? 1 : 0;
        memcpy(o, src, n);
        break;
    }
    return 1;
}

void r3df_tex_frame_begin(const r3df_out *output) {
    lastOutput = output;
    curFrame++;
    resetThisFrame = 0;
}
int r3df_tex_reset_happened(void) { return resetThisFrame; }

/* the entry for polygon p this frame (validated), or 0: read texels from VRAM (too large, arena full) */
const r3df_tex *r3df_tex_get(const r3d_ctx *c, const r3d_poly *p) {
    r3df_st.texLookups++;
    uint32_t k0 = p->textureAddr | ((uint32_t)p->textureFmt << 24) | ((uint32_t)p->transparent0 << 28);
    uint32_t k1 = p->paletteAddr, k2 = (uint32_t)p->sizeS | ((uint32_t)p->sizeT << 16);
    if (p->textureFmt == 7 || p->textureFmt == 0) k1 = 0;
    uint32_t h = ((k0 * 0x9E3779B1u) ^ (k1 * 0x85EBCA77u) ^ (k2 * 0xC2B2AE3Du)) >> 22;
    int slot;
    for (slot = (int)h; table[slot] >= 0; slot = (slot + 1) & (R3DF_TEX_HASH - 1)) {
        r3df_tex *e = &entries[table[slot]];
        if (e->k0 != k0 || e->k1 != k1 || e->k2 != k2) continue;
        if (e->kind == R3DF_TEX_NONE) return 0;
        if (e->frame == curFrame) { r3df_st.texHits++; return e; }
        uint32_t sh = r3df_known_hash(c, p, e);
        if (sh == e->hash) { e->frame = curFrame; r3df_st.texHits++; return e; }
        /* changed: decode again in place if it fits in its old storage, else as a new entry */
        r3df_st.texMismatch++;
        e->k0 = 0xFFFFFFFFu; /* retire it */
        break;
    }
    if ((uint32_t)p->sizeS * p->sizeT > R3DF_TEX_MAX || !arena) { r3df_st.texUncached++; return 0; }
    if (nEntries == R3DF_TEX_ENTRIES) return r3df_tex_overflow();
    r3df_tex *e = &entries[nEntries];
    memset(e, 0, sizeof(*e));
    e->k0 = k0; e->k1 = k1; e->k2 = k2;
    e->shT = (uint8_t)r3df_ilog2(p->sizeS);
    if (!r3df_decode(c, p, e)) return r3df_tex_overflow();
    /* A flat-Z/T opaque span stays on one texture row. Equal decoded colours
     * stay equal in a premodulated palette, even with different source indices. */
    if (e->kind == R3DF_TEX_IDX8) {
#ifdef V35_LIVE
        strip_tex_register(e);
#endif
        uint8_t *flags = r3df_arena_alloc(p->sizeT);
        if (flags) {
            const uint8_t *row = e->data;
            for (unsigned y = 0; y < p->sizeT; y++, row += p->sizeS) {
                uint32_t first = e->lut[row[0]];
                unsigned solid = 1, opaque = 1;
                for (unsigned x = 0; x < p->sizeS; x++) {
                    uint32_t colour = e->lut[row[x]];
                    solid &= colour == first;
                    opaque &= (colour >> 18) == 63;
                    if (!(solid | opaque)) break;
                }
                flags[y] = (uint8_t)(solid | (opaque << 1));
            }
            e->rowFlags = flags;
        }
    }
    e->hash = r3df_known_hash(c, p, e);
    e->frame = curFrame;
    r3df_st.texDecodes++;
    r3df_st.arenaUsed = arenaUsed;
    for (slot = (int)h; table[slot] >= 0; slot = (slot + 1) & (R3DF_TEX_HASH - 1)) {}
    table[slot] = (int16_t)nEntries++;
    if (nEntries > R3DF_TEX_HASH * 3 / 4) return r3df_tex_overflow();
    return e;
}

/* the arena or the table is full: empty them (once per frame; the caller resolves the frame's textures again) */
const r3df_tex *r3df_tex_overflow(void) {
    if (!resetThisFrame) {
        resetThisFrame = 1;
        r3df_st.texResets++;
        r3df_invalidate();
    }
    else r3df_st.texUncached++;
    return 0;
}

/* nds_r3d_watch: was any texture used this frame changed after the batch? */
int r3df_tex_changed_since(const r3d_ctx *c, const r3d_poly *p, const r3df_tex *e) {
    return r3df_source_hash(c, p, e) != e->hash;
}

/* Validate each decoded texture used in the last batch by the same source
 * ranges and comparison as r3df_tex_get. A normal redraw would take a cache
 * hit for every one. Entries refer to the shared cache, so a reset, close,
 * or a frame from another renderer makes this check inapplicable. */
int r3df_same_textures(const r3d_ctx *c) {
    if (!c->out || c->out != lastOutput) return 0;
    r3df_slots_now(c);
    for (int i = 0; i < nEntries; i++) {
        r3df_tex *e = &entries[i];
        if (e->frame != curFrame) continue;
        r3d_poly p = {0};
        p.textureAddr = e->k0 & 0xFFFFFF;
        p.textureFmt = (e->k0 >> 24) & 7;
        p.sizeS = (uint16_t)e->k2;
        p.sizeT = (uint16_t)(e->k2 >> 16);
        p.paletteAddr = e->k1;
        if (r3df_known_hash(c, &p, e) != e->hash) return 0;
    }
    return 1;
}

/* (r3dx_texgen.c; the function stays static, as its profile has it) */
extern __typeof__(r3df_source_hash) r3df_source_hash_ref __attribute__((alias("r3df_source_hash")));

/* (r3df_int.h: the r3dx_* files' variables this unit's .bss has the room for) */
int32_t r3df_vcu[257], r3df_polylines;
struct r3df_edges r3df_edges;
struct r3df_solid r3df_solid;
struct r3df_slot r3df_slots[10];
r3d_ctx r3df_noedge;
