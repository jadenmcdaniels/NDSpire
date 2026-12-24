/* An indexed layer for dense draws. Each pixel holds biased vertex Z in
 * 31..11, edge in bit 10 and a ten-bit palette index. Bit 9 of the index
 * is set iff the underlying opaque ID is nonzero. Only output (never Z)
 * uses indices 0..7, for the eight edge colours. */
enum { PAL_MASK = 1023, PAL_EDGE = 1024, PAL_SPECIAL = SCAN_TRANS | SCAN_MOD | SCAN_GOUR };
typedef struct __attribute__((may_alias)) {
    uint8_t id[1024], trans[1024];
    union { uint16_t first[128], hash[1024]; };
    uint32_t solid[128];
    uint32_t mix[2048];
    uint32_t used[2], bias, clear;
    int overflow;
} pal_scratch;
/* The unused tail of the output layer is scratch until handing the
 * completed layer to 2D. It is also overwritten on any late fallback. */
static pal_scratch *palWork;
_Static_assert(sizeof(pal_scratch) <= (R3DF_PALETTE_OFFSET-1024) * 4, "packed layer scratch");
_Static_assert(offsetof(pal_scratch, solid) == PAL_SOLID &&
    offsetof(pal_scratch, mix) == PAL_MIX, "pal_scratch ARM offsets");

/* Match texture identity and modulation, even for regenerated LUTs.
 * Reserve one contiguous range per ordinary job material. No changes
 * to the order of jobs or to the original span/curve allocations. */
static __attribute__((noinline)) int r3df_pal_build(scan_job *jobs, pal_material *mat, int n, uint32_t cc, uint32_t ca) {
    unsigned cid = ca & 63, ci = cid ? 512 : 8;
    palWork->used[0] = 8 + !cid;
    palWork->used[1] = 512 + !!cid;
    palWork->clear = 0xfffff800u | ci;
    palWork->id[ci] = cid;
    scanPalette[ci] = cc;
    memset(palWork->trans, 255, sizeof palWork->trans);
    memset(palWork->first, 0, sizeof palWork->first);
    for (int i = 0; i < n; i++) {
        scan_job *j = jobs + i;
        if (j->flags & PAL_SPECIAL) continue;
        unsigned id = j->flags & 63;
        const r3df_tex *t = mat->tex[i];
        unsigned slot = (((uintptr_t)t >> 4) ^ id ^ mat->mod[i]) & 127;
        unsigned k = palWork->first[slot];
        while (k && (mat->tex[k-1] != t || mat->mod[k-1] != mat->mod[i] || (jobs[k-1].flags & 63) != id))
            k = mat->link[k-1];
        if (k) {
            j->flags |= jobs[k-1].flags & ~(FLAG_HOLE - 1u);
            continue;
        }
        unsigned count = t->lutN, base = palWork->used[!!id];
        if (!count || base + count > (id ? 1024u : 512u)) return 0;
        if (!(j->lut[0] >> 18)) j->flags |= FLAG_HOLE;
        for (unsigned q = 0; q < count; q++) {
            uint32_t c = j->lut[q];
            if (c >> 18 != 63 && (q || c >> 18)) return 0;
            scanPalette[base+q] = c | R3DF_BIT(26);
            palWork->id[base+q] = (uint8_t)id;
        }
        palWork->used[!!id] += count;
        mat->link[i] = palWork->first[slot];
        palWork->first[slot] = (unsigned)i + 1;
        j->flags |= base << TOKEN_SHIFT;
    }
    memcpy(scanPalette, edge6, sizeof edge6);
    memset(palWork->hash, 0, sizeof palWork->hash);
    memset(palWork->solid, 0, sizeof palWork->solid);
    memset(palWork->mix, 0, sizeof palWork->mix);
    palWork->overflow = 0;
    return 1;
}

/* Exceptional results retain both IDs. The same shade over two pixels
 * with distinct last opaque IDs must remain distinguishable at edges. */
static __attribute__((noinline)) uint32_t r3df_pal_intern(uint32_t c, unsigned id, unsigned tr) {
    c |= R3DF_BIT(26);
    unsigned h = ((c ^ (id << 24) ^ (tr * 0x12345u)) * 2654435761u) >> 22;
    while (palWork->hash[h]) {
        unsigned t = palWork->hash[h];
        if (scanPalette[t] == c && palWork->id[t] == id && palWork->trans[t] == tr) return t;
        h = (h + 1) & PAL_MASK;
    }
    unsigned t = palWork->used[!!id];
    if (t == (id ? 1024u : 512u)) { palWork->overflow = 1; return palWork->clear & PAL_MASK; }
    palWork->used[!!id]++;
    palWork->hash[h] = (uint16_t)t;
    palWork->id[t] = (uint8_t)id;
    palWork->trans[t] = (uint8_t)tr;
    scanPalette[t] = c;
    return t;
}

#ifdef V35_LIVE
#include "v35_capture.inc"
#endif
__attribute__((noinline)) uint32_t r3df_pal_blend(unsigned old, unsigned key) {
    unsigned id = key & 63, result = old;
    if (palWork->trans[old] != id)
#ifdef V35_LIVE
        result = ovlRecord ? ovl_mix(old, key) : r3df_pal_intern(scan_blend(scanPalette[old], key >> 6), palWork->id[old], id);
#else
        result = r3df_pal_intern(scan_blend(scanPalette[old], key >> 6), palWork->id[old], id);
#endif
    palWork->mix[old * 2] = key;
    palWork->mix[old * 2 + 1] = result;
    return result;
}

#if defined(__arm__)
__attribute__((noinline, section(".palext"))) uint32_t r3df_pal_solid_miss(uint32_t c, unsigned id) {
    uint32_t key = (c << 6) | id;
    unsigned slot = (c * 2654435761u) >> 26;
    uint32_t r = r3df_pal_intern(c, id, 255);
    palWork->solid[slot * 2] = key;
    palWork->solid[slot * 2 + 1] = r;
    return r;
}
#endif

R3DF_INLINE unsigned r3df_pal_solid(uint32_t c, unsigned id) {
    uint32_t key = (c << 6) | id;
    unsigned slot = (c * 2654435761u) >> 26;
    if (palWork->solid[slot * 2] != key) {
        palWork->solid[slot * 2] = key;
        palWork->solid[slot * 2 + 1] = r3df_pal_intern(c, id, 255);
    }
    return palWork->solid[slot * 2 + 1];
}

R3DF_INLINE uint32_t r3df_pal_mix(uint32_t z, unsigned key) {
    unsigned t = z & PAL_MASK;
    unsigned q = palWork->mix[t * 2] == key ? palWork->mix[t * 2 + 1] : r3df_pal_blend(t, key);
    return (z & ~PAL_MASK) | q;
}

#if defined(__arm__)
extern void r3df_pal_uniform_arm(uint32_t *z, unsigned n, unsigned threshold, unsigned key,
    uint32_t *mix);
#endif

R3DF_INLINE void r3df_pal_uniform(uint32_t *z, int n, uint32_t d, uint32_t c, uint32_t id) {
    unsigned key = (c << 6) | id, threshold = (d << 11) | 2047u;
    if (!(c >> 18)) return;
#if defined(__arm__)
    if (r3df_use_asm) {
        r3df_pal_uniform_arm(z, n, threshold, key, palWork->mix);
        return;
    }
#endif
    for (int x=0; x<n; x++)
        if (z[x] > threshold) z[x] = r3df_pal_mix(z[x], key);
}

R3DF_INLINE void r3df_pal_write(uint32_t *z, const scan_job *j, unsigned ix, uint32_t c, unsigned d, int edge) {
    unsigned f = j->flags;
    uint32_t code;
    if (!(f & PAL_SPECIAL)) {
        if (!ix && (f & FLAG_HOLE)) return;
        code = (f >> TOKEN_SHIFT) + ix;
    } else if (c >> 18 == 63) {
        code = r3df_pal_solid(c, f & 63);
    } else {
        if (c >> 18 && (f & SCAN_TRANS)) {
            *z = r3df_pal_mix(*z,(c << 6) | (f & 63));
        }
        return;
    }
    *z = (d << 11) | (edge ? PAL_EDGE : 0) | code;
}
