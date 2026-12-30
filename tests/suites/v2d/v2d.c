/* v2d: g2d (src/video) against NooDS's Gpu2D on engine states built directly (no guest code runs): the named
 * cases of v2d_oracle.cpp (every BG mode, text sizes/scroll/flips/mosaic, affine, extended, bitmap, large, OBJ
 * shapes/mappings/affine/bitmap/window/semi/mosaic/priorities, windows, BLDCNT, 3D, display modes, master
 * brightness, mid-frame writes, overlapping banks) and 1,000 seeded random states. Every compared pixel of the
 * framebuffer row and the raw line must be equal, and the affine reference points must advance the same. */
#include <stdio.h>
#include <string.h>
#include "check.h"
#include "g2d_int.h"

int v2d_open(void);
int v2d_ncases(void);
const char *v2d_case(int id, long *diff, long *lines, long *fallback);
void v2d_random(unsigned seed, int nlines, long *diff, long *lines, long *fallback);
int v2d_defer_nkinds(void);
int v2d_defer(int kind, unsigned seed, const char **name);
int v2d_palette(int mode);
void v2d_batch565_check(long *diff, long *batches, long *lines);
void v2d_batch565_fuzz(int nseeds, long *diff, long *batches, long *lines, long *eng_b_batches, long lay_batches[6]);

/* The ROM is only there to construct the Core, which runs no instruction of it: an empty program, so that this suite needs
 * no test ROM and CI runs it, the strip path's fuzzer with it (issue #101) */
static uint8_t rom[0x8000];
uint32_t rom_size(void) { return sizeof rom; }
int32_t rom_read(uint32_t off, void *dst, uint32_t len)
{
    if (off >= sizeof rom) return 0;
    if (len > sizeof rom - off) len = (uint32_t) sizeof rom - off;
    memcpy(dst, rom + off, len);
    return (int32_t) len;
}
static void w32(uint32_t at, uint32_t v) { for (int i = 0; i < 4; i++) rom[at + i] = (uint8_t) (v >> (8 * i)); }
static void make_rom(void)
{
    memcpy(rom, "V2D", 3); memcpy(rom + 0x0C, "ZZZZ", 4);
    w32(0x20, 0x4000); w32(0x24, 0x02000000); w32(0x28, 0x02000000); w32(0x2C, 4);   /* the ARM9: b . */
    w32(0x30, 0x6000); w32(0x34, 0x02380000); w32(0x38, 0x02380000); w32(0x3C, 4);   /* the ARM7: b . */
    w32(0x80, sizeof rom); w32(0x84, 0x4000);
    w32(0x4000, 0xEAFFFFFEu); w32(0x6000, 0xEAFFFFFEu);
}
#ifdef __arm__
#define RANDOM_LINES 24
#define BATCH_FUZZ_SEEDS 250
#else
#define RANDOM_LINES 96   /* every other line compared, the others check g2d_skip_line */
#define BATCH_FUZZ_SEEDS 1500
#endif

/* the ARM kernels against their C references on random input (g2d_int.h; host: C against itself) */
static uint32_t ks = 99;
static uint32_t krnd(void) { ks ^= ks << 13; ks ^= ks >> 17; ks ^= ks << 5; return ks; }
static uint8_t kpages[16][4096] __attribute__((aligned(32)));
static uint32_t kpal[4096 * 4];
static uint8_t kflat[65536 + 64] __attribute__((aligned(32)));

static int full_seen;

static void kernels_agree(void)
{
    static const uint8_t *pg[256];
    static uint16_t map[64];
    static uint32_t a[264 + 8], b[264 + 8], src[264];
    int bad = 0;
    for (int p = 0; p < 16; p++)
        for (int i = 0; i < 4096; i++) kpages[p][i] = (krnd() & 3) ? (uint8_t) krnd() : 0;
    for (int i = 0; i < 4096 * 4; i++) kpal[i] = krnd() & 0x3FFFF;
    for (int i = 0; i < 65536 + 64; i++) kflat[i] = (krnd() & 3) ? (uint8_t) krnd() : 0;
    for (int it = 0; it < 4000; it++) {
        for (int i = 0; i < 256; i++) pg[i] = kpages[krnd() & 15];
        for (int i = 0; i < 64; i++) map[i] = (uint16_t) krnd();
        if (it & 1) memset(kpages[krnd() & 15] + (krnd() & 0xF00), 0, 256);   /* some all-zero rows */
        g2d_runctx c;
        c.pg = pg;
        c.brow = krnd() % (0xF0000u) & ~7u;
        c.bflip = krnd() % (0xF0000u) & ~7u;
        c.pal = kpal;
        int n = 1 + krnd() % 33, k8 = it & 2;
        c.palmask = k8 ? ((krnd() & 1) ? 0x3C00 : 0) : 0x3C0;
        for (int i = 0; i < 272; i++) a[i] = b[i] = krnd() | 0x80000000u;
        if (k8) { g2d_run8_c(a, map, n, &c); g2d_run8(b, map, n, &c); }
        else { g2d_run4_c(a, map, n, &c); g2d_run4(b, map, n, &c); }
        bad += memcmp(a, b, sizeof a) != 0;
        /* flat: rows inside one 64 KB host block */
        c.brow = (uintptr_t) &kflat[krnd() % 8 * 8];
        c.bflip = (uintptr_t) &kflat[krnd() % 8 * 8];
        for (int i = 0; i < 272; i++) a[i] = b[i] = krnd() | 0x80000000u;
        if (k8) { g2d_run8f_c(a, map, n, &c); g2d_run8f(b, map, n, &c); }
        else { g2d_run4f_c(a, map, n, &c); g2d_run4f(b, map, n, &c); }
        bad += memcmp(a, b, sizeof a) != 0;
        for (int i = 0; i < 264; i++) {
            uint32_t al = (krnd() % 3) ? 0 : (krnd() & 1) ? 63 : krnd() % 64;
            src[i] = (1u << 26) | (al << 18) | (krnd() & 0x3FFFF);
        }
        for (int i = 0; i < 272; i++) a[i] = b[i] = krnd();
        uint32_t ra = g2d_bg_3d_c(src, a), rb = g2d_bg_3d(src, b);
        bad += memcmp(a, b, sizeof a) != 0 || (ra != 0) != (rb != 0);
        for (int i = 0; i < 272; i++) a[i] = b[i] = krnd() & 0x3FFFF;
        g2d_bg_3d_over_c(src, a); g2d_bg_3d_over(src, b);
        bad += memcmp(a, b, sizeof a) != 0;
        {   /* coverage: mostly-covering lines with one hole now and then, both modes */
            static uint32_t cv[256];
            for (int i = 0; i < 256; i++) cv[i] = (1u << 26) | ((uint32_t) ((krnd() & 1) ? 63 : 1 + krnd() % 63) << 18) | (krnd() & 0x3FFFF);
            if (it % 3 == 0) cv[krnd() & 255] &= ~0xFC0000u;
            if (it % 5 == 0) cv[krnd() & 255] |= 0xFC0000u;
            if (it % 7 == 0) for (int i = 0; i < 256; i++) cv[i] |= 0xFC0000u;
            for (int m63 = 0; m63 < 2; m63++) bad += g2d_3d_full_c(cv, m63) != g2d_3d_full(cv, m63);
            full_seen += g2d_3d_full_c(cv, 1) + g2d_3d_full_c(cv, 0);
        }
        if (it & 4) for (int i = 0; i < 256; i++) src[i] |= 1u << 18;   /* all opaque: the STM path */
        for (int i = 0; i < 272; i++) a[i] = b[i] = krnd();
        g2d_bg_3d_copy_c(src, a); g2d_bg_3d_copy(src, b);
        bad += memcmp(a, b, sizeof a) != 0;
        int m = 8 * (1 + krnd() % 33);
        uint32_t v = krnd();
        for (int i = 0; i < 272; i++) a[i] = b[i] = krnd();
        g2d_fill_c(a, v, m); g2d_fill(b, v, m);
        bad += memcmp(a, b, sizeof a) != 0;
        g2d_copy_c(a + 8, src, m); g2d_copy(b + 8, src, m);
        bad += memcmp(a, b, sizeof a) != 0;
    }
    CHECK_EQ_U32(bad, 0);
    CHECK(full_seen > 100);   /* the coverage kernel saw covering lines of both kinds */
}

/* Exercise transitions between transparent runs, solid runs, and rows with arbitrary texels. */
static void flat8_runs_agree(void)
{
    static const uint8_t tiles[3][8][8] __attribute__((aligned(8))) = {
        [1] = {
            [0] = { 34, 34, 34, 34, 34, 34, 34, 34 },
            [7] = { 130, 130, 130, 130, 130, 130, 130, 130 }
        },
        [2] = {
            [0] = { 0, 34, 130, 0, 0, 34, 130, 0 },
            [7] = { 0, 0, 0, 0, 1, 2, 3, 4 }
        }
    };
    static const uint16_t map[] = {
        0, 0, 0, 1, 1, 0x1001, 0x1001, 0x1801, 0x1C01,
        0x4002, 0x4402, 0x4802, 0x4C02, 0, 0, 1, 1
    };
    enum { count = sizeof map / sizeof map[0] };
    g2d_runctx c = { .brow = (uintptr_t) tiles[0][0], .bflip = (uintptr_t) tiles[0][7], .pal = kpal };
    uint32_t a[count * 8 + 2], b[count * 8 + 2];

    for (int bank = 0; bank < 16; bank++) kpal[bank * 256] = 0x12345;
    kpal[34] = 0;   /* An opaque black palette entry still overwrites the previous layer. */
    for (int ext = 0; ext <= 1; ext++) {
        c.palmask = ext ? 0x3C00 : 0;
        for (int first = 0; first < count; first++) {
            for (int len = 1; len <= count - first; len++) {
                for (size_t i = 0; i < sizeof a / sizeof a[0]; i++)
                    a[i] = b[i] = 0x80000000u | (uint32_t) i;
                g2d_run8f_c(a + 1, map + first, len, &c);
                g2d_run8f(b + 1, map + first, len, &c);
                CHECK(memcmp(a, b, sizeof a) == 0);
                g2d_run8basef_c(a + 1, map + first, len, &c);
                g2d_run8basef(b + 1, map + first, len, &c);
                CHECK(memcmp(a, b, sizeof a) == 0);
            }
        }
    }
}

/* dec09-2dcache: every new RGB565 strip, 3D, OBJ and turn ARM kernel against its C reference */
static void fast565_kernels_agree(void)
{
    static uint16_t sa[G2D_STRIP_MAX][G2D_STRIP_STRIDE] __attribute__((aligned(32)));
    static uint16_t sb[G2D_STRIP_MAX][G2D_STRIP_STRIDE] __attribute__((aligned(32)));
    static uint16_t pal565[4096];
    static uint16_t map[64];
    static uint32_t src3d[256], turn_a[256 * 3], turn_b[256 * 3];
    static uint8_t wm[256];
    int bad = 0;

    for (int i = 0; i < 4096; i++) pal565[i] = (uint16_t) krnd();
    for (int i = 0; i < 65536 + 64; i++) kflat[i] = (krnd() & 3) ? (uint8_t) krnd() : 0;
    /* Sprinkle uniform and empty tiles to hit all run paths (empty runs, solid runs, mixed rows) */
    memset(kflat, 0, 64);
    memset(kflat + 64, 0x2A, 64);
    memset(kflat + 128, 0, 32);
    memset(kflat + 128 + 32, 0x55, 32);

    for (int it = 0; it < 600; it++) {
        for (int i = 0; i < 40; i++) {
            uint32_t r = krnd();
            if ((r & 7) == 0) map[i] = (uint16_t) ((r & 0xFC00) | 0);
            else if ((r & 7) == 1) map[i] = (uint16_t) ((r & 0xFC00) | 1);
            else if ((r & 7) == 2) map[i] = (uint16_t) ((r & 0xFC00) | 2);
            else map[i] = (uint16_t) r;
            if (i > 0 && (krnd() & 3) == 0) map[i] = map[i - 1];   /* repeated runs */
        }
        int n = 1 + (int) (krnd() % 33);
        int nrows = 1 + (int) (krnd() % G2D_STRIP_MAX);
        int fy = (int) (krnd() % (uint32_t) (9 - nrows));
        int align_off = (int) (krnd() & 7);   /* tests BOTH 4-byte and 2-byte aligned dst! */
        uint32_t fillv = krnd();
        for (int r = 0; r < G2D_STRIP_MAX; r++)
            for (int x = 0; x < G2D_STRIP_STRIDE; x++) sa[r][x] = sb[r][x] = (uint16_t) (fillv ^ (r * 31 + x));

        g2d_stripctx sc;
        sc.brow = (uintptr_t) (kflat + fy * 8);
        sc.bflip = (uintptr_t) (kflat + (7 - fy) * 8);
        sc.pal = pal565;
        sc.palmask = (krnd() & 1) ? 0x1E00u : 0u;
        sc.nrows = nrows;
        g2d_strip8basef_565_c(&sa[0][G2D_STRIP_PAD - align_off], map, n, &sc);
        g2d_strip8basef_565(&sb[0][G2D_STRIP_PAD - align_off], map, n, &sc);
        bad += memcmp(sa, sb, sizeof sa) != 0;

        for (int r = 0; r < G2D_STRIP_MAX; r++)
            for (int x = 0; x < G2D_STRIP_STRIDE; x++) sa[r][x] = sb[r][x] = (uint16_t) (fillv ^ (r * 17 + x));
        g2d_strip8f_565_c(&sa[0][G2D_STRIP_PAD - align_off], map, n, &sc);
        g2d_strip8f_565(&sb[0][G2D_STRIP_PAD - align_off], map, n, &sc);
        bad += memcmp(sa, sb, sizeof sa) != 0;

        sc.brow = (uintptr_t) (kflat + fy * 4);
        sc.bflip = (uintptr_t) (kflat + (7 - fy) * 4);
        sc.palmask = 0x1E0u;
        for (int r = 0; r < G2D_STRIP_MAX; r++)
            for (int x = 0; x < G2D_STRIP_STRIDE; x++) sa[r][x] = sb[r][x] = (uint16_t) (fillv ^ (r * 13 + x));
        g2d_strip4f_565_c(&sa[0][G2D_STRIP_PAD - align_off], map, n, &sc);
        g2d_strip4f_565(&sb[0][G2D_STRIP_PAD - align_off], map, n, &sc);
        bad += memcmp(sa, sb, sizeof sa) != 0;

        /* turn2_565 & turn4_565 */
        memset(turn_a, 0x5A, sizeof turn_a);
        memset(turn_b, 0x5A, sizeof turn_b);
        g2d_turn2_565_c(&sa[0][G2D_STRIP_PAD], &sa[1][G2D_STRIP_PAD], turn_a, 12);
        g2d_turn2_565(&sa[0][G2D_STRIP_PAD], &sa[1][G2D_STRIP_PAD], turn_b, 12);
        bad += memcmp(turn_a, turn_b, sizeof turn_a) != 0;

        memset(turn_a, 0xA5, sizeof turn_a);
        memset(turn_b, 0xA5, sizeof turn_b);
        g2d_turn4_565_c(&sa[0][G2D_STRIP_PAD], &sa[1][G2D_STRIP_PAD],
                        &sa[2][G2D_STRIP_PAD], &sa[3][G2D_STRIP_PAD], turn_a, 12);
        g2d_turn4_565(&sa[0][G2D_STRIP_PAD], &sa[1][G2D_STRIP_PAD],
                      &sa[2][G2D_STRIP_PAD], &sa[3][G2D_STRIP_PAD], turn_b, 12);
        bad += memcmp(turn_a, turn_b, sizeof turn_a) != 0;

        /* raster-census: turn8 (eight rows 1 KB apart) against its C reference and against four turn2 calls */
        {
            static uint32_t rows8[8 * 256], t8a[256 * 5], t8b[256 * 5], t8c[256 * 5];
            for (int i = 0; i < 8 * 256; i++) rows8[i] = (it & 2) && (i & 1) ? rows8[i - 1] : krnd();
            memset(t8a, 0x3C, sizeof t8a); memset(t8b, 0x3C, sizeof t8b); memset(t8c, 0x3C, sizeof t8c);
            g2d_turn8_c(rows8, t8a + 1, 20);
            g2d_turn8(rows8, t8b + 1, 20);
            for (int k = 0; k < 4; k++) g2d_turn2_c(rows8 + (6 - 2 * k) * 256, rows8 + (7 - 2 * k) * 256, t8c + 1 + k, 20);
            bad += memcmp(t8a, t8b, sizeof t8a) != 0;
            bad += memcmp(t8a, t8c, sizeof t8a) != 0;
        }

        /* 3D -> 565 copy, win, over */
        for (int x = 0; x < 256; x++) {
            uint32_t al = (krnd() % 4 == 0) ? 0 : (krnd() & 1) ? 63 : (krnd() % 64);
            src3d[x] = (1u << 26) | (al << 18) | (krnd() & 0x3FFFFu);
            wm[x] = (uint8_t) krnd();
            /* Unblended 2D RGB565 colors (bit 5 of G5 = 0) for exact 3D-over test */
            uint16_t c15 = (uint16_t) krnd();
            sa[0][x] = sb[0][x] = (uint16_t) (((c15 & 0x1Fu) << 11) | ((c15 & 0x3E0u) << 1) | ((c15 >> 10) & 0x1Fu));
        }
        uint32_t bd = krnd() & 0xFFFFu;
        int init_bd = it & 1;
        g2d_bg_3d_copy_565_c(src3d, sa[0], bd, init_bd);
        g2d_bg_3d_copy_565(src3d, sb[0], bd, init_bd);
        bad += memcmp(sa[0], sb[0], 256 * 2) != 0;

        for (int x = 0; x < 256; x++) sa[0][x] = sb[0][x] = (uint16_t) krnd();
        g2d_bg_3d_win_565_c(src3d, sa[0], wm, 1u << (it & 3), bd, init_bd);
        g2d_bg_3d_win_565(src3d, sb[0], wm, 1u << (it & 3), bd, init_bd);
        bad += memcmp(sa[0], sb[0], 256 * 2) != 0;

        for (int x = 0; x < 256; x++) {
            uint16_t c15 = (uint16_t) krnd();
            sa[0][x] = sb[0][x] = (uint16_t) (((c15 & 0x1Fu) << 11) | ((c15 & 0x3E0u) << 1) | ((c15 >> 10) & 0x1Fu));
        }
        g2d_bg_3d_over_565_c(src3d, sa[0]);
        g2d_bg_3d_over_565(src3d, sb[0]);
        bad += memcmp(sa[0], sb[0], 256 * 2) != 0;

        /* OBJ 4bpp & 8bpp flat painters */
        int nt = 1 + (int) (krnd() & 7), hf = (int) (krnd() & 1), ox = (int) (krnd() % (256 - nt * 8 + 1));
        const uint8_t *rowp = kflat + ((krnd() & 0x3F0) << 2);
        const uint16_t *opal = pal565 + (krnd() & 0xF0);
        for (int x = 0; x < 256; x++) sa[0][x] = sb[0][x] = (uint16_t) krnd();
        g2d_obj4f_565_c(sa[0] + ox, rowp, nt, opal, hf);
        g2d_obj4f_565(sb[0] + ox, rowp, nt, opal, hf);
        bad += memcmp(sa[0], sb[0], 256 * 2) != 0;
        for (int x = 0; x < 256; x++) sa[0][x] = sb[0][x] = (uint16_t) krnd();
        g2d_obj8f_565_c(sa[0] + ox, rowp, nt, pal565, hf);
        g2d_obj8f_565(sb[0] + ox, rowp, nt, pal565, hf);
        bad += memcmp(sa[0], sb[0], 256 * 2) != 0;

        /* Window-masked 4bpp OBJ & 4bpp OBJ-window mask kernels */
        for (int x = 0; x < 256; x++) sa[0][x] = sb[0][x] = (uint16_t) krnd();
        g2d_obj4fw_565_c(sa[0] + ox, rowp, nt, opal, wm + ox, hf);
        g2d_obj4fw_565(sb[0] + ox, rowp, nt, opal, wm + ox, hf);
        bad += memcmp(sa[0], sb[0], 256 * 2) != 0;

        uint8_t wma[256], wmb[256];
        memcpy(wma, wm, 256); memcpy(wmb, wm, 256);
        uint32_t ow = krnd() & 0x3Fu;
        g2d_obj4f_wmask_c(wma + ox, rowp, nt, ow, hf);
        g2d_obj4f_wmask(wmb + ox, rowp, nt, ow, hf);
        bad += memcmp(wma, wmb, 256) != 0;
    }
    CHECK_EQ_U32(bad, 0);
}

void suite_run(void)
{
    kernels_agree();
    flat8_runs_agree();
    fast565_kernels_agree();
    make_rom();
    CHECK_EQ_U32(v2d_open(), 0);
    {
        long bdiff = 0, bbatches = 0, blines = 0;
        uint32_t t8 = g2d_turn8_calls;
        v2d_batch565_check(&bdiff, &bbatches, &blines);
        CHECK_EQ_U32(bdiff, 0);
        CHECK(bbatches >= 40 && blines >= 4000);
        CHECK(g2d_turn8_calls - t8 >= 20);   /* raster-census: the 8-line turn was taken (and matched, bdiff) */
        fprintf(stderr, "v2d: batch565: %ld batches (%ld lines): %ld differing pixels; %u 8-line turns\n", bbatches,
                blines, bdiff, (unsigned) (g2d_turn8_calls - t8));
    }
    {
        long fdiff = 0, fbatches = 0, flines = 0, fb_b = 0, flay[6] = { 0 };
        v2d_batch565_fuzz(BATCH_FUZZ_SEEDS, &fdiff, &fbatches, &flines, &fb_b, flay);
        CHECK_EQ_U32(fdiff, 0);
#ifdef __arm__
        CHECK(fbatches >= 40 && flines >= 2000 && fb_b >= 10);
        for (int k = 0; k < 5; k++) CHECK(flay[k] >= 5);
#else
        CHECK(fbatches >= 250 && flines >= 15000 && fb_b >= 80);
        for (int k = 0; k < 5; k++) CHECK(flay[k] >= 30);
#endif
        CHECK_EQ_U32(flay[5], 0);
        fprintf(stderr, "v2d: batch565 fuzz (%d seeds): %ld batches (%ld engine B, %ld lines, lay=%ld/%ld/%ld/%ld/%ld/%ld): %ld errors\n",
                BATCH_FUZZ_SEEDS, fbatches, fb_b, flines, flay[0], flay[1], flay[2], flay[3], flay[4], flay[5], fdiff);
    }
    for (int mode = 0; mode < 9; mode++) CHECK(v2d_palette(mode));   /* 5..8: EXP-0113 */
    long tot = 0, fb = 0;
    int n = v2d_ncases();
    CHECK(n >= 40);
    for (int i = 0; i < n; i++) {
        long diff, lines, fall;
        const char *name = v2d_case(i, &diff, &lines, &fall);
        if (diff) fprintf(stderr, "v2d case %d \"%s\": %ld differing pixels over %ld lines\n", i, name, diff, lines);
        CHECK_EQ_U32(diff, 0);
        CHECK(lines > 0 || fall > 0);
        if (!strncmp(name, "dec05 twod", 10)) {   /* lines: decided again as g2d_draw_line decides; fall: declined */
            printf("v2d: a 3D line again: %ld lines decided again as g2d_draw_line, %ld declined, %ld differing\n", lines, fall, diff);
            CHECK(lines > 100 && fall > 100);
        }
        tot += lines;
        fb += fall;
    }
    CHECK(fb > 0);  /* the overlap case went to NooDS */
    /* v2d3: a write of each kind between due lines' moments and the frame's end (v2d_oracle.cpp defer_frame) */
    for (int k = 0; k < v2d_defer_nkinds(); k++) {
        int bad = 0;
        const char *name = "";
        for (unsigned s = 1; s <= 6; s++) bad += v2d_defer(k, s * 101 + k, &name);
        if (bad) fprintf(stderr, "v2d defer \"%s\": %d of 6 frames differ\n", name, bad);
        CHECK_EQ_U32(bad, 0);
    }
    long rdiff = 0, rlines = 0, rfall = 0, bad = 0;
    for (unsigned s = 1; s <= 1000; s++) {
        long diff, lines, fall;
        v2d_random(s, RANDOM_LINES, &diff, &lines, &fall);
        if (diff && bad++ < 5) fprintf(stderr, "v2d random seed %u: %ld differing pixels\n", s, diff);
        rdiff += diff;
        rlines += lines;
        rfall += fall;
    }
    CHECK_EQ_U32(rdiff, 0);
    CHECK(rlines > 1000);
    fprintf(stderr, "v2d: %d cases (%ld lines), 1000 random states (%ld lines, %ld declined): %ld differing pixels\n",
            n, tot, rlines, rfall, rdiff);
}

/* the NooDS wrapper (noods_core.cpp) references the frontend's vblank hook; this suite never runs frames */
#include "fe_api.h"
int fe_vblank(const nds_frame_t *f) { (void) f; return 0; }
