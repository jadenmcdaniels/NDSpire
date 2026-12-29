/* Synthetic packed scan. Check the same image against the uncached renderer
 * on each hit, including animation, texture invalidation and lease revocation. */
#include <assert.h>
#include <stdint.h>
#include <string.h>
static uint8_t lease[1750000] __attribute__((aligned(8)));
static unsigned ge = 1, filled, requests, limit = sizeof lease;
unsigned v35_epoch(void) { return ge; }
void *v35_take(unsigned bytes) {
    ++requests;
    bytes = (bytes + 7) & ~7u;
    if (!ge || bytes > limit - filled) return NULL;
    uint8_t *p = lease + filled;
    filled += bytes;
    memset(p, 0xc5, bytes);
    return p;
}
static void revoke(unsigned generation) {
    memset(lease, 0xd4, sizeof lease);
    filled = 0;
    ge = generation;
}

#include "r3df_raster.c"
static unsigned key = 1;
unsigned v35_key(const void *p, unsigned k) { return k == 49 ? key : 0; }
static unsigned twin, asked;   /* what v35_same answers, and how often it was asked */
unsigned v35_same(unsigned id, const void *p, unsigned k) {
    (void)id, (void)p, (void)k;
    ++asked;
    return twin;
}
static r3d_poly faces[64];
static r3d_vertex points[256];
static unsigned fb[49152];
static uint16_t edges[8], palbuf[8192];
static uint8_t source[131072];
static uint8_t *textures[4] = {source}, *pals[6] = {(uint8_t *)palbuf};
static r3df_out output;
static r3d_ctx c = {.clearDepth = 32767,
                    .clearColor = 0x1f0000,
                    .polys = faces,
                    .verts = points,
                    .fb = {fb},
                    .out = &output,
                    .edgeColor = edges,
                    .tex3D = textures,
                    .pal3D = pals,
                    .disp3DCnt = 41};
/* EXP-0113: every frame also goes out to a portrait and a flat RGB565 target in turn. A picture said to be sent must
 * be the token picture, whether it was recorded, fetched, painted over, edge marked or drawn plain. */
static unsigned sentPlain, sentCached;
static void frame(const r3d_ctx *x, int n, int line) {
    static uint16_t lcd[256 * 256] __attribute__((aligned(4)));
    static unsigned turn;
    unsigned seenBefore = v35_admits + v35_hits;
    memset(lcd, 0x5a, sizeof lcd);
    r3df_lcd.dx = ++turn & 1 ? 240 : 1;
    r3df_lcd.dy = turn & 1 ? -1 : 256;
    r3df_lcd.at = turn & 1 ? lcd + 215 : lcd;
    uint16_t *at = r3df_lcd.at;
    r3df_frame(x, n, line);
    r3df_lcd.at = NULL;
    assert(!r3df_lcd.sent == !x->out->palette && r3df_lcd.lutless == (r3df_lcd.sent ? 1024 : 0));
    if (!r3df_lcd.sent) return;
    assert(r3df_lcd.sent == at);
    const uint16_t *t = (const uint16_t *)(const void *)x->fb[0];
    for (int y = 0; y < 192; y++)
        for (int px = 0; px < 256; px++)
            assert(at[px * r3df_lcd.dx + y * r3df_lcd.dy] ==
                   r3df_lcd_565(x->fb[0][R3DF_PALETTE_OFFSET + t[y * 256 + px]]));
    if (v35_admits + v35_hits != seenBefore) sentCached++; else sentPlain++;
}
static void face(int i, int x, int y, int w, int h, int z, int dz, int id, int fmt, int addr, int alpha) {
    faces[i] = (r3d_poly){.vertices = 4 * i,
                          .size = 4,
                          .alpha = alpha,
                          .id = id,
                          .textureFmt = fmt,
                          .textureAddr = addr,
                          .sizeS = 8,
                          .sizeT = 8};
    for (int j = 0; j < 4; j++) {
        int dx = j >= 2, dy = j == 1 || j == 2;
        points[4 * i + j] = (r3d_vertex){.x = x + w * dx,
                                         .y = y + h * dy,
                                         .z = z + dz * dy,
                                         .w = 1030,
                                         .color = 262143,
                                         .s = dx * 124,
                                         .t = dy * 124};
    }
}
/* Reject a recording after multiple bands have advanced their tile
 * walkers. Compare the full retry to a draw with recording disabled. */
static void check_backoff(void) {
    static unsigned expected[49152];
    limit = sizeof lease;
    revoke(4);
    frame(&c, 51, 0);
    assert(v35_cached(key));
    unsigned hits = v35_hits;
    key = 2;
    faces[19].id = 5;
    r3df_scan_palette = 2;
    frame(&c, 51, 0);
    r3df_out_unpack(&output, fb);
    memcpy(expected, fb, sizeof fb);
    r3df_scan_palette = 3;
    frame(&c, 51, 0);
    assert(holdoff == 8 && !v35_cached(key));
    r3df_out_unpack(&output, fb);
    assert(!memcmp(expected, fb, sizeof fb));
    frame(&c, 51, 0);
    assert(holdoff == 7 && !v35_cached(key));
    key = 1;
    faces[19].id = 0;
    frame(&c, 51, 0);
    assert(holdoff == 7 && v35_hits == hits + 1);

    /* A generation change clears the shared backoff. A tail beyond
     * clear depth delays only its own key, leaving other keys eligible. */
    revoke(5);
    key = 2;
    for (int j = 0; j < 4; j++) points[4 * 50 + j].z = 0xffffff;
    frame(&c, 51, 0);
    assert(!holdoff && !penalty && (scanDelay[1] & 0x7fu) == 15);
    for (int j = 0; j < 4; j++) points[4 * 50 + j].z = 500;
    frame(&c, 51, 0);
    assert((scanDelay[1] & 0x7fu) == 14 && !v35_cached(key));
    key = 1;
    frame(&c, 51, 0);
    assert(v35_cached(key) && (scanDelay[1] & 0x7fu) == 14);
}

/* Traverse more than one batch of reversible edges in both directions.
 * Exhaust the lease on a tentative edge and verify that rollback preserved
 * the image and the previous palette. */
static void check_cursor(void) {
    static uint16_t frame[256 * 192], image[256 * 192];
    static uint32_t palette[1024], decoded[1024];
    revoke(6);
    limit = sizeof lease;
    for (unsigned i = 0; i < 1024; i++) palette[i] = i * 2654435769u;
    for (unsigned id = 1; id <= 36; id++) {
        for (unsigned i = 0; i < 256 * 192; i++) frame[i] = (i + id * 2) & 511;
        frame[1023] = 0;
        assert(v35_store_record(id, frame, palette, 512, 512, 8));
    }
    /* Each bad token follows a tentative palette addition and many
     * changes to the cursor. Cover both lanes, both palette gaps and
     * the halfword-aligned scalar fallback. */
    static _Alignas(4) uint16_t bad[256 * 192 + 1];
    unsigned attempts = requests;
    for (unsigned offset = 0; offset < 2; offset++) {
        uint16_t *p = bad + offset;
        for (unsigned i = 0; i < 256 * 192; i++) p[i] = i & 255;
        p[0] = 512;
        for (unsigned lane = 0; lane < 2; lane++) {
            p[40960 + lane] = lane ? 513 : 256;
            assert(!v35_store_packed(37, p, palette, 256, 513, 8));
            assert(!v35_cached(37) && v35_room() && requests == attempts);
            unsigned count;
            assert(v35_fetch(36, image, decoded, &count) && count == 512);
            assert(!memcmp(image, frame, sizeof frame));
            p[40960 + lane] = lane;
        }
        p[1] = 1024;
        assert(!v35_store_record(37, p, palette, 512, 1024, 8));
        assert(!v35_cached(37) && v35_room() && requests == attempts);
    }
    limit = filled;
    frame[1023] = 512;
    assert(!v35_store_record(37, frame, palette, 512, 513, 8));
    assert(!v35_cached(37));
    for (unsigned id = 1; id <= 36; id += 35) {
        unsigned count;
        assert(v35_fetch(id, image, decoded, &count) && count == 512);
        for (unsigned i = 0; i < 256 * 192; i++) {
            unsigned expected = i == 1023 ? 0 : (i + id * 2) & 511;
            assert(image[i] < count && decoded[image[i]] == palette[expected]);
        }
    }
}

/* A new view with a stored view's polygons takes its picture (every hit is compared with the raw scan: V35_VERIFY). */
static void check_twin(void) {
    limit = sizeof lease;
    revoke(7);
    key = 1;
    twin = 0;
    frame(&c, 51, 0);
    unsigned hits = v35_hits, admits = v35_admits, stores = v35_stores, n;
    assert(v35_cached(1) && v35_stored_count() == 1);
    /* one that is not stored is no twin: the view is drawn and stored as any new one */
    key = 3;
    twin = 9;
    frame(&c, 51, 0);
    assert(v35_hits == hits && v35_admits == admits + 1 && v35_owner_of(3) == 3 && v35_stored_count() == 2);
    key = 2;
    twin = 1;
    frame(&c, 51, 0);
    assert(v35_hits == hits + 1 && v35_stores == stores + 1 && v35_owner_of(2) == 1 && v35_stored_count() == 2);
    /* from then on without asking */
    n = asked;
    twin = 0;
    frame(&c, 51, 0);
    assert(v35_hits == hits + 2 && asked == n);
    /* a stored view never becomes another's twin, and an alias cannot own another alias */
    v35_alias(3, 1);
    assert(v35_owner_of(3) == 3);
    v35_alias(4, 2);
    assert(v35_owner_of(4) == 4);
    /* cold pause skips picture storing after 52 new views, and wakes up on an unstored revisit */
    revoke(8);
    assert(!v35_cached(2) && v35_owner_of(2) == 2 && v35_stored_count() == 0);
    for (unsigned k = 1; k <= 52; k++) {
        key = k;
        frame(&c, 51, 0);
        assert(v35_cached(k));
    }
    key = 53;
    frame(&c, 51, 0);
    assert(!v35_cached(53));
    key = 54;
    frame(&c, 51, 0);
    assert(!v35_cached(54));
    /* revisiting unstored witness 53 wakes picture storing immediately */
    key = 53;
    frame(&c, 51, 0);
    assert(v35_cached(53) && v35_owner_of(53) == 53);
    /* forgotten with the pool */
    revoke(9);
    key = 2;
    assert(!v35_cached(2) && v35_owner_of(2) == 2 && v35_stored_count() == 0);
    frame(&c, 51, 0);
    assert(v35_hits == hits + 2 && v35_admits == admits + 55 && v35_owner_of(2) == 2);
}
/* A twin whose picture does not suit this frame is no twin: the view stores its own at once and hits from then on. */
static void check_twin_mismatch(void) {
    limit = sizeof lease;
    for (unsigned k = 0; k < 2; k++) {
        revoke(10 + k);
        key = 1;
        twin = 0;
        frame(&c, 51, 0);
        assert(v35_cached(1));
        unsigned hits = v35_hits, admits = v35_admits;
        /* the registers differ, then a background texture */
        if (k) source[0] ^= 3;
        else edges[1] ^= 5;
        key = 2;
        twin = 1;
        frame(&c, 51, 0);
        assert(v35_owner_of(2) == 2 && v35_cached(2) && v35_admits == admits + 1 && v35_hits == hits);
        frame(&c, 51, 0);
        assert(v35_hits == hits + 1);
        if (k) source[0] ^= 3;
        else edges[1] ^= 5;
        key = 1;
        frame(&c, 51, 0);
        assert(v35_hits == hits + 2);
    }
    /* an alias goes when its owner's record does (r3df_invalidate drops the records, the pool stays) */
    revoke(12);
    key = 1;
    twin = 0;
    frame(&c, 51, 0);
    key = 2;
    twin = 1;
    frame(&c, 51, 0);
    assert(v35_owner_of(2) == 1);
    r3df_invalidate();
    frame(&c, 51, 0);
    unsigned hits = v35_hits;
    frame(&c, 51, 0);
    assert(v35_owner_of(2) == 2 && v35_cached(2) && v35_hits == hits + 1);
    twin = 0;
}
/* Returning from a W-buffered frame (where r3df_prep_rows sets R3DF_CUT_LAZY) to a Z-buffered view must still
 * hit the view cache, and all three frame/band state bits (LAZY, SOLID, FAR) must stay out of V35Regs.cuts
 * while real switch bits remain part of the key. */
static void check_wbuf_state_bits(void) {
    limit = sizeof lease;
    revoke(13);
    key = 1;
    twin = 0;
    const int savedCuts = r3df_cuts;
    frame(&c, 51, 0);
    assert(v35_cached(1));
    unsigned hits = v35_hits;
    frame(&c, 51, 0);
    assert(v35_hits == hits + 1);

    /* Draw a W-buffered frame through the general walker so r3df_prep_rows sets R3DF_CUT_LAZY on ARM. */
    static r3d_poly wface[1];
    static r3d_vertex wverts[4];
    wface[0] = (r3d_poly){.vertices = 0, .size = 4, .alpha = 63, .wBuffer = 1};
    for (int j = 0; j < 4; j++) {
        int dx = j >= 2, dy = j == 1 || j == 2;
        wverts[j] = (r3d_vertex){.x = 10 + 40 * dx, .y = 10 + 40 * dy, .z = 500, .w = 1030, .color = 262143};
    }
    r3d_ctx wc = c;
    wc.polys = wface;
    wc.verts = wverts;
    frame(&wc, 1, 0);
#if defined(__arm__)
    assert((r3df_cuts & R3DF_CUT_LAZY) != 0);
#endif
    /* Returning to the Z-buffered view must hit again and clear R3DF_CUT_LAZY. */
    frame(&c, 51, 0);
    assert(v35_hits == hits + 2);
    assert((r3df_cuts & R3DF_CUT_LAZY) == 0);

    /* Directly verify v35_try masks LAZY, SOLID and FAR out of V35Regs.cuts even if set on entry. */
    uint32_t ccol = R3DF_BIT(26) | rgba5to6(((c.clearColor & 0x001F0000) >> 1) | (c.clearColor & 0x00007FFF));
    int32_t cdep = (c.clearDepth == 0x7FFF) ? 0xFFFFFF : (int32_t)(c.clearDepth << 9);
    uint32_t cat = ((c.clearColor & R3DF_BIT(15)) >> 2) | ((c.clearColor & 0x3F000000) >> 18) |
                   ((c.clearColor & 0x3F000000) >> 24);
    r3df_cuts = savedCuts | R3DF_CUT_LAZY | R3DF_CUT_SOLID | R3DF_CUT_FAR;
    assert(v35_try(&c, ccol, cdep, cat, 51) > 0);
    assert(v35_hits == hits + 3);
    r3df_cuts = savedCuts & ~(R3DF_CUT_LAZY | R3DF_CUT_SOLID | R3DF_CUT_FAR);
    assert(v35_try(&c, ccol, cdep, cat, 51) > 0);
    assert(v35_hits == hits + 4);

    /* Real switch bits must still invalidate the cached view match. */
    r3df_cuts = savedCuts ^ R3DF_CUT_ORDER;
    frame(&c, 51, 0);
    assert(v35_hits == hits + 4);
    r3df_cuts = savedCuts;
    frame(&c, 51, 0);
    assert(v35_hits == hits + 5);
}
/* EXP-0113: the assembler kernels of r3df_lcd_arm.S against the C ones (on a PC: C against itself), at every row, with
 * bits above the token in the depth rows, tokens at any halfword, and nothing written outside the picture. */
static void check_lcd_kernels(void) {
    static uint32_t z[1024] __attribute__((aligned(32)));
    static uint16_t t[2052] __attribute__((aligned(32)));
    static uint16_t want[2][256 * 260] __attribute__((aligned(32))), got[2][256 * 260] __attribute__((aligned(32)));
    static uint16_t lut16[1024] __attribute__((aligned(32)));
    unsigned rnd = 77;
    int was = r3df_use_asm;
    r3df_lcd_t old = r3df_lcd;
    r3df_lcd.lut = lut16;
    for (int i = 0; i < 1024; i++) lut16[i] = (uint16_t)((rnd = rnd * 1103515245u + 12345) >> 16);
    for (int turn = 0; turn < 2; turn++) {
        r3df_lcd.dx = turn ? 240 : 1;
        r3df_lcd.dy = turn ? -1 : 256;
        for (int shift = 0; shift < 4; shift++) {
            memset(want, 0x5a, sizeof want);
            memset(got, 0x5a, sizeof got);
            for (int y = 0; y < 192; y += 4) {
                for (int i = 0; i < 1024; i++) z[i] = (rnd = rnd * 1103515245u + 12345) ^ rnd >> 15;
                for (int i = 0; i < 1024; i++) t[shift + i] = (rnd = rnd * 1103515245u + 12345) >> 20 & 1023;
                for (int fast = 0; fast < 2; fast++) {
                    r3df_use_asm = fast;
                    uint16_t (*o)[256 * 260] = fast ? got : want;
                    r3df_lcd.at = o[0] + (turn ? 215 : 512);
                    r3df_lcd_rows(z, y);
                    r3df_lcd.at = o[1] + (turn ? 215 : 512);
                    r3df_lcd_tokens(t + shift, y);
                }
                for (int i = 0; i < 1024; i++) {
                    int at = (turn ? 215 : 512) + (i & 255) * r3df_lcd.dx + (y + (i >> 8)) * r3df_lcd.dy;
                    assert(want[0][at] == lut16[z[i] & 1023] && want[1][at] == lut16[t[shift + i]]);
                }
            }
            assert(!memcmp(want, got, sizeof want));
        }
    }
    r3df_use_asm = was;
    r3df_lcd = old;
}
int main(void) {
    assert(!r3df_open(1 << 20));
    for (int i = 0; i < 16; i++) palbuf[i] = i * 0x103;
    for (int i = 0; i < 128; i++) source[i] = i;
    for (int i = 0; i < 48; i++) face(i, i % 8 * 32, i / 8 * 32, 32, 32, 1000, 0, 0, 3, 0, 63);
    face(48, 102, 65, 50, 54, 300, 0, 7, 1, 128, 63);
    face(49, 113, 77, 10, 8, 405, -3, 0, 3, 64, 27);
    face(50, 111, 73, 17, 17, 500, 0, 0, 3, 32, 63);
    assert(r3df_scan_palette == 3);
    for (int j = 0; j < 20; j++) {
        for (int i = 0; i < 64; i++) source[128 + i] = 0x60 | ((j + i) & 15);
        for (int i = 32; i < 64; i++) source[i] = j + i;
        faces[49].alpha = j % 2 ? 63 : 35;
        face(50, 111 + j % 3, 73, 17 - j % 3, 17, 500, 0, 0, 3, 32, 63);
        frame(&c, 51, 0);
    }
    assert(v35_admits == 1 && v35_hits == 19);
    source[0] ^= 3;
    frame(&c, 51, 0);
    assert(v35_hits == 19);
    source[0] ^= 3;
    frame(&c, 51, 0);
    assert(v35_hits == 20);
    edges[1] ^= 5;
    frame(&c, 51, 0);
    assert(v35_hits == 20);
    edges[1] ^= 5;
    for (int i = 0; i < 64; i++) source[128 + i] = 0xe0 | ((i) & 15);
    frame(&c, 51, 0);
    assert(v35_hits == 20);
    r3df_invalidate();
    frame(&c, 51, 0);
    assert(v35_hits == 20);
    revoke(0);
    frame(&c, 51, 0);
    assert(v35_hits == 20);
    revoke(2);
    for (int i = 0; i < 64; i++) source[128 + i] = 0x60 | (i & 15);
    frame(&c, 51, 0);
    assert(v35_admits == 2);
    frame(&c, 51, 0);
    assert(v35_hits == 21);

    revoke(3);
    limit = 32768;
    frame(&c, 51, 0);
    frame(&c, 51, 0);
    assert(v35_hits == 21 && v35_admits == 2 && !filled && requests == 3);
    check_backoff();
    check_twin();
    check_twin_mismatch();
    check_wbuf_state_bits();
    r3df_close();
    check_cursor();
    check_lcd_kernels();
    assert(sentPlain > 4 && sentCached > 20);
    puts("v35_view ok");
}
