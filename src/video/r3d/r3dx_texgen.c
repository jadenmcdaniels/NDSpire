/* r3dx_texgen.c (EXP-0118): a texture's source is hashed again only when it can have changed.
 *
 * r3df_tex_get checked every texture of a frame by hashing its texels and palette (mkds: 1.5 ms a frame, most of it cache
 * misses). A VRAM bank that is a texture or palette slot is in no memory map of either CPU, so its bytes change only
 * after a write to its VRAMCNT register takes it away, and the slot's bytes also when another bank is put there.
 * Memory::writeVramCnt counts those writes by bank (nds_vram_gen); a loaded state drops the whole cache
 * (Gpu3DRenderer::loadState). So at the start of a frame (and of r3df_same_textures) each of the 4 + 6 slots whose bank or
 * count is not what it was gets the new epoch, and a texture none of whose slots has a later epoch than its last hash
 * has the hash it had. A slot that points outside the banks (the tests' own memory) is new every time, and a texture whose
 * bytes run past the end of a slot (r3df_hash_pal_range reads on) is hashed every time, as before. */
#include "r3df_int.h"

#if defined(__arm__)
#define TG_FN __attribute__((noinline, section(".palext")))
#else
#define TG_FN __attribute__((noinline))
#endif

uint32_t r3df_source_hash_ref(const r3d_ctx *c, const r3d_poly *p, const r3df_tex *e); /* r3df_tex.c r3df_source_hash */

struct r3df_vram r3df_vram;
uint32_t r3df_texknown[2];
static uint32_t epoch, lastChange;

/* the banks from vramA on: A-D 128 KB, E 64 KB, F and G 16 KB (Memory; interp_glue.cpp asserts it) */
const uint16_t r3d_pal_bytes[8] = { 0, 64, 8, 32, 512, 0, 16, 0 };

TG_FN void r3df_slots_now(const r3d_ctx *c) {
    const uint32_t e = epoch + 1;
    for (int s = 0; s < 10; s++) {
        const uint8_t *const p = s < 4 ? c->tex3D[s] : c->pal3D[s - 4];
        uint32_t gen = 0;
        if (p) {
            const uintptr_t at = (uintptr_t)p - (uintptr_t)r3df_vram.banks;
            if (!r3df_vram.gen || at >= 0x98000) { r3df_slots[s].p = 0; r3df_slots[s].epoch = epoch = lastChange = e; r3df_slots[s].gen = 1; continue; }
            gen = r3df_vram.gen[at < 0x80000 ? at >> 17 : at < 0x90000 ? 4 : at < 0x94000 ? 5 : 6];
        }
        if (r3df_slots[s].p == p && r3df_slots[s].gen == gen) continue;
        r3df_slots[s].p = p; r3df_slots[s].gen = gen; r3df_slots[s].epoch = epoch = lastChange = e;
    }
}

/* the hash the slots say is still true; r3dwatch=1 on the PC takes it again and counts the untrue ones */
static uint32_t still(const r3d_ctx *c, const r3d_poly *p, const r3df_tex *e) {
    r3df_texknown[0]++;
#if !defined(__arm__)
    if (nds_r3d_watch && r3df_source_hash_ref(c, p, e) != e->hash) r3df_texknown[1]++;
#else
    (void)c; (void)p;
#endif
    return e->hash;
}

/* (r3df_tex.c r3df_tex4x4_index_addr) */
static uint32_t index_addr(uint32_t a) { return 0x20000 + (a % 0x20000) / 2 + ((a / 0x20000 == 2) ? 0x10000 : 0); }

static uint32_t tex_slots(uint32_t addr, uint32_t len) {
    uint32_t m = 0;
    for (uint32_t s = addr >> 17; s < 4 && s <= (addr + len - 1) >> 17; s++) m |= 1u << s;
    return m;
}
/* the slots the texture's hash reads (bits 0-3 texture, 4-9 palette), bit 31 always; 0: not to be told by the slots */
static uint32_t source_slots(const r3d_poly *p, const r3df_tex *e) {
    static const uint8_t bpp[8] = { 0, 8, 2, 4, 8, 2, 8, 16 };
    const uint32_t len = (uint32_t)p->sizeS * p->sizeT * bpp[p->textureFmt] / 8;
    uint32_t m = 1u << 31 | tex_slots(p->textureAddr & ~3u, (len + 3) & ~3u);
    if (p->textureFmt == 5) {
        m |= tex_slots(index_addr(p->textureAddr) & ~3u, ((len / 2) + 3) & ~3u);
        for (uint32_t k = 0; k < e->nsets; k++) {
            const uint32_t a = p->paletteAddr + (e->sets[k] & 0x3FFFu) * 4;
            if ((a & 0x3FFF) > 0x3FF8) return 0;
            if (a >> 14 < 6) m |= 16u << (a >> 14);
        }
    }
    else if (r3d_pal_bytes[p->textureFmt]) {
        const uint32_t a = p->paletteAddr & ~3u, n = (r3d_pal_bytes[p->textureFmt] + (p->paletteAddr & 3) + 3) & ~3u;
        if ((a & 0x3FFF) + n > 0x4000) return 0;
        if (a >> 14 < 6) m |= 16u << (a >> 14);
    }
    return m;
}

/* the hash of the texture's source as it is in the frame's slots */
TG_FN uint32_t r3df_known_hash(const r3d_ctx *c, const r3d_poly *p, r3df_tex *e) {
    if (e->slots) {
        if (e->epoch >= lastChange) return still(c, p, e);
        uint32_t m = e->slots & 0x3FF;
        int s = 0;
        while (m && !((m & 1) && r3df_slots[s].epoch > e->epoch)) { m >>= 1; s++; }
        if (!m) { e->epoch = epoch; return still(c, p, e); }
    }
    const uint32_t h = r3df_source_hash_ref(c, p, e);
    /* (a hash that is not the entry's leaves it to be hashed again: r3df_same_textures does not retire the entry, and the
     * redraw that follows must see the change too. frame 0: a new entry, whose hash this is) */
    if (h == e->hash || !e->frame) { e->slots = source_slots(p, e); e->epoch = epoch; }
    return h;
}

TG_FN void r3df_tex_frame_open(const r3d_ctx *c) {
    r3df_slots_now(c);
    r3df_tex_frame_begin(c->out);
}
TG_FN int r3df_same_textures_now(const r3d_ctx *c) {
    return r3df_same_textures(c);
}

const uint16_t r3df_zero2[2] = { 0, 0 };
static inline uint32_t tg_rotl(uint32_t x, int r) { return (x << r) | (x >> (32 - r)); }
static void tg_hash_words(uint32_t *ha, uint32_t *hb, const uint32_t *p, uint32_t n) {
    uint32_t a = *ha, b = *hb;
    for (; n >= 4; n -= 4, p += 4) {
        a += p[0]; b = tg_rotl(b ^ p[1], 5); a = tg_rotl(a, 3) ^ p[2]; b += p[3];
    }
    for (; n; n--, p++) { a = tg_rotl(a + *p, 7); b ^= a; }
    *ha = a; *hb = b;
}
/* palette words [addr, addr + nwords * 4) across 16 KB slots (addr 4-aligned): same hash as r3df_hash_words in-slot */
TG_FN void r3df_hash_pal_words(const r3d_ctx *c, uint32_t *ha, uint32_t *hb, uint32_t addr, uint32_t nwords) {
    uint32_t len = nwords << 2;
    while (len) {
        uint32_t s = addr >> 14, room = 0x4000 - (addr & 0x3FFF), n = len < room ? len : room;
        const uint8_t *p = s < 6 ? c->pal3D[s] : 0;
        if (p) tg_hash_words(ha, hb, (const uint32_t *)(p + (addr & 0x3FFF)), n >> 2);
        else { *ha = tg_rotl(*ha, 13) ^ 0xA5A5A5A5u; *hb += n; }
        addr += n; len -= n;
    }
}
