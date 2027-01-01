/* lz4s.h. Written from scratch for NDSpire from the public LZ4 frame and block format descriptions and the XXH32 one. */
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include "lz4s.h"

static uint32_t rd32(const uint8_t *p) { return p[0] | (uint32_t) p[1] << 8 | (uint32_t) p[2] << 16 | (uint32_t) p[3] << 24; }
static void wr32(uint8_t *p, uint32_t v) { p[0] = (uint8_t) v; p[1] = (uint8_t) (v >> 8); p[2] = (uint8_t) (v >> 16); p[3] = (uint8_t) (v >> 24); }

#define FRAME_MAGIC 0x184D2204u
#define SKIP_MAGIC  0x184D2A50u
/* version 1, blocks independent of each other, a checksum of the contents; blocks of 64 KB at most; then the second
 * byte of the XXH32 of these two */
static const uint8_t descriptor[2] = { 0x64, 0x40 };
#define DESCRIPTOR_CHECK ((uint8_t) (lz4s_xxh32(descriptor, 2) >> 8))

/* ---- XXH32, seed 0, fed in pieces of a multiple of 16 bytes but for the last ---- */

#define P1 2654435761u
#define P2 2246822519u
#define P3 3266489917u
#define P4 668265263u
#define P5 374761393u
#define ROL(x, r) ((x) << (r) | (x) >> (32 - (r)))

typedef struct { uint32_t v[4], n; uint8_t rest[16]; uint32_t rest_n; } xxh;

static void xxh_start(xxh *x)
{
    memset(x, 0, sizeof *x);
    x->v[0] = P1 + P2;
    x->v[1] = P2;
    x->v[3] = 0u - P1;
}

static void xxh_add(xxh *x, const uint8_t *p, uint32_t n)
{
    uint32_t a = x->v[0], b = x->v[1], c = x->v[2], d = x->v[3];
    x->n += n;
    if (((uintptr_t) p & 3u) == 0) {
        for (; n >= 16; n -= 16, p += 16) {
            uint32_t w[4];
            memcpy(w, __builtin_assume_aligned(p, 4), 16);   /* (little-endian, as everything NDSpire runs on) */
            a = ROL(a + w[0] * P2, 13) * P1;
            b = ROL(b + w[1] * P2, 13) * P1;
            c = ROL(c + w[2] * P2, 13) * P1;
            d = ROL(d + w[3] * P2, 13) * P1;
        }
    } else {
        for (; n >= 16; n -= 16, p += 16) {
            a = ROL(a + rd32(p) * P2, 13) * P1;
            b = ROL(b + rd32(p + 4) * P2, 13) * P1;
            c = ROL(c + rd32(p + 8) * P2, 13) * P1;
            d = ROL(d + rd32(p + 12) * P2, 13) * P1;
        }
    }
    x->v[0] = a; x->v[1] = b; x->v[2] = c; x->v[3] = d;
    memcpy(x->rest, p, n);
    x->rest_n = n;
}

static uint32_t xxh_end(const xxh *x)
{
    const uint8_t *p = x->rest;
    uint32_t h = x->n >= 16 ? ROL(x->v[0], 1) + ROL(x->v[1], 7) + ROL(x->v[2], 12) + ROL(x->v[3], 18) : P5, n = x->rest_n;
    h += x->n;
    for (; n >= 4; n -= 4, p += 4) h = ROL(h + rd32(p) * P3, 17) * P4;
    for (; n; n--, p++) h = ROL(h + *p * P5, 11) * P1;
    h = (h ^ h >> 15) * P2;
    h = (h ^ h >> 13) * P3;
    return h ^ h >> 16;
}

uint32_t lz4s_xxh32(const void *data, uint32_t n)
{
    xxh x;
    xxh_start(&x);
    xxh_add(&x, data, n);
    return xxh_end(&x);
}

/* ---- one block ---- */

#define HASH_BITS 12
#define MIN_MATCH 4u
#define LAST_LITERALS 5u        /* (the format: a block ends in 5 literals or more, its last match starts 12 before it) */
#define MATCH_LIMIT 12u

static uint8_t *put_length(uint8_t *o, uint32_t v)
{
    for (; v >= 255; v -= 255) *o++ = 255;
    *o++ = (uint8_t) v;
    return o;
}

/* how far s + a and s + b stay the same, up to s + end (a < b) */
static uint32_t same_run(const uint8_t *s, uint32_t a, uint32_t b, uint32_t end)
{
    uint32_t from = b;
    if (((a ^ b) & 3u) == 0) {
        while (b < end && (b & 3u)) { if (s[a] != s[b]) return b - from; a++; b++; }
        const uint32_t *x = (const uint32_t *) (const void *) (s + a), *y = (const uint32_t *) (const void *) (s + b);
        while (b + 4 <= end && *x == *y) { x++; y++; a += 4; b += 4; }
    }
    while (b < end && s[a] == s[b]) { a++; b++; }
    return b - from;
}

/* s (aligned, n <= LZ4S_BLOCK) packed into d; 0 when that takes n bytes or more */
static uint32_t pack_block(const uint8_t *s, uint32_t n, uint8_t *d, uint16_t *table)
{
    uint8_t *o = d, *const end = d + n;
    uint32_t lit = 0, i = 1;
    memset(table, 0, sizeof *table << HASH_BITS);
    if (n > MATCH_LIMIT) {
        const uint32_t last = n - MATCH_LIMIT, tail = n - LAST_LITERALS;
        uint32_t tries = 0;
        while (i <= last) {
            uint32_t w = rd32(s + i), from, len;
            if (w == 0 && s[i - 1] == 0) {       /* a run of zeros: told a word at a time, no table */
                uint32_t e = i + 4;
                while (e < tail && (e & 3u) && !s[e]) e++;
                if (!(e & 3u)) {
                    const uint32_t *z = (const uint32_t *) (const void *) (s + e);
                    while (e + 4 <= tail && !*z) { z++; e += 4; }
                }
                while (e < tail && !s[e]) e++;
                from = i - 1;
                len = e - i;
            } else {
                uint32_t h = (w * P1) >> (32 - HASH_BITS);
                from = table[h];
                table[h] = (uint16_t) i;
                if (from >= i || rd32(s + from) != w) {
                    i += 1 + (tries++ >> 6);     /* (data that does not pack is gone through faster and faster) */
                    continue;
                }
                while (i > lit && from && s[i - 1] == s[from - 1]) { i--; from--; }
                len = MIN_MATCH + same_run(s, from + MIN_MATCH, i + MIN_MATCH, tail);
            }
            tries = 0;
            uint32_t nl = i - lit, ml = len - MIN_MATCH;
            if (o + nl + nl / 255 + ml / 255 + 8 > end) return 0;
            *o++ = (uint8_t) ((nl < 15 ? nl : 15) << 4 | (ml < 15 ? ml : 15));
            if (nl >= 15) o = put_length(o, nl - 15);
            memcpy(o, s + lit, nl);
            o += nl;
            *o++ = (uint8_t) (i - from);
            *o++ = (uint8_t) ((i - from) >> 8);
            if (ml >= 15) o = put_length(o, ml - 15);
            i += len;
            lit = i;
            if (i <= last) {
                uint32_t p = i - 2;
                table[(rd32(s + p) * P1) >> (32 - HASH_BITS)] = (uint16_t) p;
            }
        }
    }
    uint32_t nl = n - lit;
    if (o + nl + nl / 255 + 2 >= end) return 0;
    *o++ = (uint8_t) ((nl < 15 ? nl : 15) << 4);
    if (nl >= 15) o = put_length(o, nl - 15);
    memcpy(o, s + lit, nl);
    return (uint32_t) (o + nl - d);
}

/* s (n bytes) unpacked into d; the length, or -1: not a block, or one of more than cap bytes */
static int32_t unpack_block(const uint8_t *s, uint32_t n, uint8_t *d, uint32_t cap)
{
    const uint8_t *const se = s + n;
    uint32_t at = 0;
    for (;;) {
        if (s >= se) return -1;
        uint32_t tok = *s++, len = tok >> 4, c;
        if (len == 15)
            do { if (s >= se || len > cap) return -1; c = *s++; len += c; } while (c == 255);
        if (len > (uint32_t) (se - s) || len > cap - at) return -1;
        memcpy(d + at, s, len);
        s += len;
        at += len;
        if (s == se) return (int32_t) at;        /* (the last one has no match) */
        if (se - s < 2) return -1;
        uint32_t back = s[0] | (uint32_t) s[1] << 8;
        s += 2;
        if (!back || back > at) return -1;
        len = tok & 15u;
        if (len == 15)
            do { if (s >= se || len > cap) return -1; c = *s++; len += c; } while (c == 255);
        len += MIN_MATCH;
        if (len > cap - at) return -1;
        if (back == 1) memset(d + at, d[at - 1], len);
        else if (back >= len) memcpy(d + at, d + at - back, len);
        else for (uint32_t k = 0; k < len; k++) d[at + k] = d[at + k - back];
        at += len;
    }
}

/* ---- the file ---- */

struct lz4s_pack {
    lz4s_out out;
    void *ctx;
    xxh sum;
    uint32_t fill;              /* bytes waiting in `in` */
    uint8_t last[8];
    int begun, failed;
    uint32_t in[LZ4S_BLOCK / 4];                /* (aligned) */
    uint8_t packed[4 + LZ4S_BLOCK];
    uint16_t table[1u << HASH_BITS];
};

lz4s_pack *lz4s_pack_new(lz4s_out out, void *ctx)
{
    lz4s_pack *p = malloc(sizeof *p);
    if (!p) return NULL;
    memset(p, 0, offsetof(struct lz4s_pack, in));
    p->out = out;
    p->ctx = ctx;
    xxh_start(&p->sum);
    return p;
}

void lz4s_pack_free(lz4s_pack *p) { free(p); }

static int emit(lz4s_pack *p, const void *d, uint32_t n)
{
    if (!p->failed && p->out(p->ctx, d, n)) p->failed = 1;
    return p->failed ? -1 : 0;
}

static int emit_block(lz4s_pack *p)
{
    uint8_t *in = (uint8_t *) p->in;
    uint32_t n = p->fill;
    p->fill = 0;
    if (!p->begun) {
        uint8_t h[7];
        wr32(h, FRAME_MAGIC);
        h[4] = descriptor[0];
        h[5] = descriptor[1];
        h[6] = DESCRIPTOR_CHECK;
        p->begun = 1;
        if (emit(p, h, sizeof h)) return -1;
    }
    if (!n) return 0;
    xxh_add(&p->sum, in, n);
    if (n >= 8) memcpy(p->last, in + n - 8, 8);
    else { memmove(p->last, p->last + n, 8 - n); memcpy(p->last + 8 - n, in, n); }
    uint32_t k = pack_block(in, n, p->packed + 4, p->table);
    wr32(p->packed, k ? k : n | 0x80000000u);    /* (one that does not get smaller goes as it is) */
    if (!k) memcpy(p->packed + 4, in, n);
    return emit(p, p->packed, 4 + (k ? k : n));
}

int lz4s_pack_add(lz4s_pack *p, const void *data, uint32_t n)
{
    const uint8_t *s = data;
    while (n && !p->failed) {
        uint32_t k = LZ4S_BLOCK - p->fill;
        if (k > n) k = n;
        memcpy((uint8_t *) p->in + p->fill, s, k);
        p->fill += k;
        s += k;
        n -= k;
        if (p->fill == LZ4S_BLOCK) (void) emit_block(p);
    }
    return p->failed ? -1 : 0;
}

int lz4s_pack_end(lz4s_pack *p)
{
    uint8_t t[8 + LZ4S_TAIL];
    (void) emit_block(p);
    wr32(t, 0);                                  /* no more blocks */
    wr32(t + 4, xxh_end(&p->sum));
    wr32(t + 8, SKIP_MAGIC);
    wr32(t + 12, LZ4S_TAIL - 8);
    wr32(t + 16, p->sum.n);
    wr32(t + 20, 0);
    memcpy(t + 24, p->last, 8);
    return emit(p, t, sizeof t);
}

int lz4s_is_packed(const uint8_t *head, uint32_t n)
{
    return n >= 7 && rd32(head) == FRAME_MAGIC && head[4] == descriptor[0] && head[5] == descriptor[1] && head[6] == DESCRIPTOR_CHECK;
}

uint32_t lz4s_size(const uint8_t tail[LZ4S_TAIL])
{
    return rd32(tail) == SKIP_MAGIC && rd32(tail + 4) == LZ4S_TAIL - 8 && !rd32(tail + 12) ? rd32(tail + 8) : 0;
}

/* The packed file read in pieces of 64 KB (a command each): at least n bytes from its place on, in memory. */
#define WINDOW 65536u
typedef struct { lz4s_in in; void *ctx; uint32_t size, off, have, at; uint8_t *b; } rdr;

static const uint8_t *need(rdr *r, uint32_t n)
{
    if (r->have - r->at < n) {
        uint32_t keep = r->have - r->at;
        memmove(r->b, r->b + r->at, keep);
        r->at = 0;
        r->have = keep;
        uint32_t k = WINDOW;
        if (k > r->size - r->off) k = r->size - r->off;
        if (keep + k < n || r->in(r->ctx, r->off, r->b + keep, k)) return NULL;
        r->off += k;
        r->have += k;
    }
    const uint8_t *p = r->b + r->at;
    r->at += n;
    return p;
}

int lz4s_unpack(lz4s_in in, void *in_ctx, uint32_t file_size, uint8_t *mem, uint32_t size, lz4s_out out, void *out_ctx)
{
    /* (what is kept when a piece is read: less than one block and its length) */
    uint8_t *b = malloc(4 + LZ4S_BLOCK + WINDOW), *piece = mem ? NULL : malloc(LZ4S_BLOCK);
    rdr r = { in, in_ctx, file_size, 0, 0, 0, b };
    const uint8_t *p;
    uint32_t at = 0;
    if (!b || (!mem && !piece)) { free(b); free(piece); return LZ4S_NO_MEMORY; }
    int ok = (p = need(&r, 7)) && lz4s_is_packed(p, 7);
    xxh sum;
    xxh_start(&sum);
    while (ok) {
        if (!(p = need(&r, 4))) { ok = 0; break; }
        uint32_t k = rd32(p), raw = k >> 31;
        k &= 0x7FFFFFFFu;
        if (!k && !raw) break;
        uint32_t cap = size - at < LZ4S_BLOCK ? size - at : LZ4S_BLOCK;
        uint8_t *d = mem ? mem + at : piece;
        /* (every block but the last is a whole LZ4S_BLOCK: the checksum goes on in words) */
        if (!cap || (at & (LZ4S_BLOCK - 1u)) || k > LZ4S_BLOCK || !(p = need(&r, k))) { ok = 0; break; }
        int32_t got = raw ? (k <= cap ? (int32_t) k : -1) : unpack_block(p, k, d, cap);
        if (got <= 0) { ok = 0; break; }
        if (raw) memcpy(d, p, k);
        xxh_add(&sum, d, (uint32_t) got);
        at += (uint32_t) got;
        if (!mem && out(out_ctx, d, (uint32_t) got)) ok = 0;
    }
    ok = ok && at == size && (p = need(&r, 4)) && rd32(p) == xxh_end(&sum);
    free(b);
    free(piece);
    return ok ? 0 : -1;
}
