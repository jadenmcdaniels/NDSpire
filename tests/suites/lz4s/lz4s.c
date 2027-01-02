/* Written from scratch for NDSpire to test lz4s (portable C on host and ARMv5TE assembly kernels on ARM926EJ-S). */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"
#include "lz4s.h"

typedef struct {
    uint8_t *b;
    uint32_t n, cap, fail_at;
    int check_sectors;
    int bad_align, bad_sector;
} membuf;

static int buf_out(void *c, const void *d, uint32_t n)
{
    membuf *m = c;
    if (m->check_sectors) {
        if (((uintptr_t) d & 3u) != 0) m->bad_align = 1;
        if ((n & 511u) != 0) m->bad_sector = 1;
    }
    if (m->fail_at && m->n + n > m->fail_at) return -1;
    if (m->n + n > m->cap) {
        uint32_t nc = (m->n + n) * 2u;
        if (nc < 4096u) nc = 4096u;
        uint8_t *nb = realloc(m->b, nc);
        if (!nb) return -1;
        m->b = nb;
        m->cap = nc;
    }
    memcpy(m->b + m->n, d, n);
    m->n += n;
    return 0;
}

static int buf_in(void *c, uint32_t off, void *d, uint32_t n)
{
    membuf *m = c;
    if (off > m->n || n > m->n - off) return -1;
    memcpy(d, m->b + off, n);
    return 0;
}

static void fill_pattern(uint8_t *d, uint32_t n, int kind, uint32_t *rng)
{
    uint32_t x = *rng;
    for (uint32_t i = 0; i < n; i++) {
        x ^= x << 13; x ^= x >> 17; x ^= x << 5;
        switch (kind) {
        case 0: d[i] = 0; break;                                               /* all-zero fast path */
        case 1: d[i] = (uint8_t) x; break;                                     /* incompressible raw blocks */
        case 2: d[i] = 0x5Au; break;                                           /* back=1 non-zero RLE */
        case 3: d[i] = (uint8_t) (i & 1u ? 0xA5u : 0x3Cu); break;              /* back=2 RLE */
        case 4: d[i] = (uint8_t) ((i % 3u) * 73u + 11u); break;                /* back=3 overlapping */
        case 5: d[i] = (uint8_t) ((i & 3u) * 41u + 7u); break;                 /* back=4 RLE */
        case 6: d[i] = (uint8_t) ((i % 5u) * 53u + 3u); break;                 /* back=5 overlapping */
        case 7: d[i] = (uint8_t) ((i % 17u) * 19u + 1u); break;                /* back=17 general copy */
        case 8: d[i] = (i & 1024u) ? (uint8_t) x : 0u; break;                  /* mixed zeros (rle1_zero_fast) + random */
        default: d[i] = ((i >> 7) % 3u) ? (uint8_t) (x % 5u) : 0u; break;      /* DS-like sparse structured RAM */
        }
    }
    *rng = x;
}

static void test_xxh32(void)
{
    CHECK_EQ_U32(lz4s_xxh32("", 0), 0x02CC5D05u);
    CHECK_EQ_U32(lz4s_xxh32("a", 1), 0x550D7456u);
    CHECK_EQ_U32(lz4s_xxh32("abc", 3), 0x32D153FFu);
    CHECK_EQ_U32(lz4s_xxh32("Nobody inspects the spammish repetition", 39), 0xE2293B2Fu);

    /* Unaligned pointers and lengths spanning 0..128 bytes must match aligned hashing. */
    uint8_t buf[256];
    for (uint32_t i = 0; i < sizeof buf; i++) buf[i] = (uint8_t) (i * 37u + 13u);
    for (uint32_t len = 0; len <= 128u; len += 7u) {
        uint32_t ref = lz4s_xxh32(buf, len);
        for (uint32_t off = 1; off < 4u; off++) {
            uint8_t tmp[132];
            memcpy(tmp + off, buf, len);
            CHECK_EQ_U32(lz4s_xxh32(tmp + off, len), ref);
        }
    }
    /* All-zero 32 KB hash must match both aligned and unaligned paths. */
    static uint8_t zbuf[LZ4S_BLOCK + 4u];
    memset(zbuf, 0, sizeof zbuf);
    CHECK_EQ_U32(lz4s_xxh32(zbuf, LZ4S_BLOCK), lz4s_xxh32(zbuf + 1, LZ4S_BLOCK));
}

static void test_roundtrip_and_fuzz(void)
{
    static const uint32_t sizes[] = {
        16u, 17u, 24u, 25u, 31u, 32u, 33u, 64u, 127u, 511u, 512u, 513u,
        2048u, 4096u, LZ4S_BLOCK - 1u, LZ4S_BLOCK, LZ4S_BLOCK + 1u, LZ4S_BLOCK + 16u,
        2u * LZ4S_BLOCK, 2u * LZ4S_BLOCK + 137u, 140000u
    };
    const uint32_t max_n = 140000u;
    uint8_t *d = malloc(max_n + 8u);
    uint8_t *back = malloc(max_n + 8u);
    CHECK(d != NULL && back != NULL);
    if (!d || !back) { free(d); free(back); return; }

    uint32_t rng = 0x12345678u;
    for (int kind = 0; kind < 10; kind++) {
        for (unsigned s = 0; s < sizeof sizes / sizeof *sizes; s++) {
            uint32_t n = sizes[s];
            uint32_t in_off = (kind + s) & 3u;
            uint8_t *src = d + in_off;
            fill_pattern(src, n, kind, &rng);

            membuf m = { 0 };
            m.check_sectors = 1;
            lz4s_pack *p = lz4s_pack_new(buf_out, &m);
            CHECK(p != NULL);
            for (uint32_t at = 0; at < n; ) {
                rng = rng * 1664525u + 1013904223u;
                /* Mix exact LZ4S_BLOCK aligned feeds (zero-copy path) and odd piece sizes. */
                uint32_t k = (rng & 3u) == 0 ? LZ4S_BLOCK : (1u + (rng >> 8) % 40000u);
                if (k > n - at) k = n - at;
                CHECK(lz4s_pack_add(p, src + at, k) == 0);
                at += k;
            }
            CHECK(!m.bad_align && !m.bad_sector);
            m.check_sectors = 0;
            CHECK(lz4s_pack_end(p) == 0);
            lz4s_pack_free(p);

            CHECK(m.n <= n + 4u * (n / LZ4S_BLOCK + 1u) + 7u + 8u + LZ4S_TAIL);
            CHECK(lz4s_is_packed(m.b, m.n));
            CHECK_EQ_U32(lz4s_size(m.b + m.n - LZ4S_TAIL), n);
            CHECK(memcmp(m.b + m.n - 8u, src + n - 8u, 8u) == 0);

            /* Unpack into aligned and unaligned memory destinations, checking sentinel byte. */
            uint32_t dst_off = (kind == 0 || kind == 8) ? (s & 3u) : ((kind + s) & 3u);
            uint8_t *dst = back + dst_off;
            dst[n] = 0xA5u;
            CHECK(lz4s_unpack(buf_in, &m, m.n, dst, n, NULL, NULL) == 0);
            CHECK(memcmp(dst, src, n) == 0 && dst[n] == 0xA5u);

            /* Streamed unpack (mem == NULL). */
            if (n <= LZ4S_BLOCK + 16u || kind == 0 || kind == 1 || kind == 8) {
                membuf o = { 0 };
                CHECK(lz4s_unpack(buf_in, &m, m.n, NULL, n, buf_out, &o) == 0);
                CHECK(o.n == n && memcmp(o.b, src, n) == 0);
                free(o.b);
            }

            /* Wrong target size must be rejected without writing past cap. */
            dst[n - 1u] = 0x5Au;
            CHECK(lz4s_unpack(buf_in, &m, m.n, dst, n - 1u, NULL, NULL) == -1 && dst[n - 1u] == 0x5Au);
            dst[n] = 0xA5u;
            CHECK(lz4s_unpack(buf_in, &m, m.n, dst, n + 1u, NULL, NULL) == -1);

            /* Random bit flips and truncations must fail cleanly without overrun. */
            int trials = (n == LZ4S_BLOCK || n == 2u * LZ4S_BLOCK + 137u) ? 24 : 8;
            for (int t = 0; t < trials; t++) {
                rng = rng * 1664525u + 1013904223u;
                uint32_t at = (rng >> 8) % m.n;
                uint32_t cut = (t & 3) == 3 ? at : m.n;
                uint8_t was = m.b[at];
                if (cut == m.n) m.b[at] ^= (uint8_t) (1u << ((rng >> 5) & 7u));
                membuf c = { m.b, cut, cut, 0, 0, 0, 0 };
                dst[n] = 0xA5u;
                int r = lz4s_unpack(buf_in, &c, cut, dst, n, NULL, NULL);
                CHECK((r == -1 || (r == 0 && memcmp(dst, src, n) == 0)) && dst[n] == 0xA5u);
                m.b[at] = was;
            }
            free(m.b);
        }
    }

    /* Empty stream (0 bytes) packs and unpacks cleanly. */
    {
        membuf m = { 0 };
        lz4s_pack *p = lz4s_pack_new(buf_out, &m);
        CHECK(p != NULL && lz4s_pack_end(p) == 0);
        lz4s_pack_free(p);
        CHECK(lz4s_is_packed(m.b, m.n) && lz4s_size(m.b + m.n - LZ4S_TAIL) == 0u);
        uint8_t guard = 0xA5u;
        CHECK(lz4s_unpack(buf_in, &m, m.n, &guard, 0u, NULL, NULL) == 0 && guard == 0xA5u);
        free(m.b);
    }

    free(d);
    free(back);
}

void suite_run(void)
{
    test_xxh32();
    test_roundtrip_and_fuzz();
}
