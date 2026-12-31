/* Raw DEFLATE decoder (table-driven: a 10-bit first-level table, canonical decode beyond; slow decode() loop follows
 * Mark Adler's zlib contrib/puff/puff.c, zlib licence, see LICENSING.md). */
#include "inflate.h"
#include <string.h>

#define FB 10 /* first-level table bits */

typedef struct {
    uint16_t count[16];
    uint16_t sym[288];
    uint16_t fast[1u << FB]; /* len << 9 | sym, 0 = code longer than FB bits */
} huff_t;

typedef struct {
    const uint8_t *src; uint32_t pos, end, over;
    uint32_t buf; int cnt;
    uint8_t *dst; uint32_t out, dlen;
} st_t;

static void need(st_t *s, int n)
{
    while (s->cnt < n) {
        uint32_t b = 0;
        if (s->pos < s->end) b = s->src[s->pos++]; else s->over++;
        s->buf |= b << s->cnt; s->cnt += 8;
    }
}
static uint32_t bits(st_t *s, int n)
{
    uint32_t v;
    if (!n) return 0;
    need(s, n); v = s->buf & ((1u << n) - 1); s->buf >>= n; s->cnt -= n; return v;
}

static int build(huff_t *h, const uint8_t *len, int n)
{
    uint16_t offs[16], next[16];
    int i, l, left = 1, code = 0;
    memset(h->count, 0, sizeof h->count);
    memset(h->fast, 0, sizeof h->fast);
    for (i = 0; i < n; i++) h->count[len[i]]++;
    h->count[0] = 0;
    for (l = 1; l < 16; l++) { left = (left << 1) - h->count[l]; if (left < 0) return -1; }
    offs[1] = 0; next[1] = 0;
    for (l = 1; l < 15; l++) {
        offs[l + 1] = offs[l] + h->count[l];
        code = (code + h->count[l]) << 1; next[l + 1] = (uint16_t)code;
    }
    for (i = 0; i < n; i++) {
        l = len[i];
        if (!l) continue;
        h->sym[offs[l]++] = (uint16_t)i;
        if (l <= FB) {
            uint32_t c = next[l]++, r = 0, k;
            for (k = 0; k < (uint32_t)l; k++) r |= ((c >> k) & 1) << (l - 1 - k);
            for (k = r; k < (1u << FB); k += 1u << l) h->fast[k] = (uint16_t)(l << 9 | i);
        } else next[l]++;
    }
    return 0;
}

static int decode(st_t *s, const huff_t *h)
{
    int len, code = 0, first = 0, index = 0;
    uint16_t e;
    need(s, 15);
    e = h->fast[s->buf & ((1u << FB) - 1)];
    if (e) { len = e >> 9; s->buf >>= len; s->cnt -= len; return e & 511; }
    for (len = 1; len < 16; len++) {
        int count;
        code |= (int)(s->buf & 1); s->buf >>= 1; s->cnt--;
        count = h->count[len];
        if (code - count < first) return h->sym[index + (code - first)];
        index += count; first += count; first <<= 1; code <<= 1;
    }
    return -1;
}

static const uint16_t lbase[29] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
static const uint8_t lext[29] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
static const uint16_t dbase[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
static const uint8_t dext[30] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};

static int codes(st_t *s, const huff_t *lh, const huff_t *dh)
{
    for (;;) {
        int sym = decode(s, lh);
        if (sym < 0) return -1;
        if (sym < 256) {
            if (s->out >= s->dlen) return -1;
            s->dst[s->out++] = (uint8_t)sym;
        } else if (sym == 256) return 0;
        else {
            uint32_t len, dist, i;
            int d;
            sym -= 257;
            if (sym >= 29) return -1;
            len = lbase[sym] + bits(s, lext[sym]);
            d = decode(s, dh);
            if (d < 0 || d >= 30) return -1;
            dist = dbase[d] + bits(s, dext[d]);
            if (dist > s->out || len > s->dlen - s->out) return -1;
            for (i = 0; i < len; i++) { s->dst[s->out] = s->dst[s->out - dist]; s->out++; }
        }
    }
}

int rom_inflate(const uint8_t *src, uint32_t srclen, uint8_t *dst, uint32_t dlen)
{
    st_t s;
    huff_t lh, dh;
    static const uint8_t order[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
    int last;
    s.src = src; s.pos = 0; s.end = srclen; s.over = 0; s.buf = 0; s.cnt = 0; s.dst = dst; s.out = 0; s.dlen = dlen;
    do {
        uint32_t type;
        last = (int)bits(&s, 1); type = bits(&s, 2);
        if (type == 0) {
            uint32_t n, nn, i;
            bits(&s, s.cnt & 7);
            n = bits(&s, 16); nn = bits(&s, 16);
            if ((n ^ 0xFFFF) != nn || n > s.dlen - s.out) return -1;
            for (i = 0; i < n; i++) s.dst[s.out++] = (uint8_t)bits(&s, 8);
        } else if (type == 1) {
            uint8_t l[288]; int i;
            for (i = 0; i < 144; i++) l[i] = 8;
            for (; i < 256; i++) l[i] = 9;
            for (; i < 280; i++) l[i] = 7;
            for (; i < 288; i++) l[i] = 8;
            build(&lh, l, 288);
            memset(l, 5, 30);
            build(&dh, l, 30);
            if (codes(&s, &lh, &dh)) return -1;
        } else if (type == 2) {
            uint8_t l[320]; int nl = (int)bits(&s, 5) + 257, nd = (int)bits(&s, 5) + 1, nc = (int)bits(&s, 4) + 4, i;
            if (nl > 286 || nd > 30) return -1;
            memset(l, 0, 19);
            for (i = 0; i < nc; i++) l[order[i]] = (uint8_t)bits(&s, 3);
            if (build(&lh, l, 19)) return -1;
            for (i = 0; i < nl + nd;) {
                int sym = decode(&s, &lh), rep, v = 0;
                if (sym < 0) return -1;
                if (sym < 16) l[i++] = (uint8_t)sym;
                else {
                    if (sym == 16) { if (!i) return -1; v = l[i - 1]; rep = 3 + (int)bits(&s, 2); }
                    else if (sym == 17) rep = 3 + (int)bits(&s, 3);
                    else rep = 11 + (int)bits(&s, 7);
                    if (i + rep > nl + nd) return -1;
                    while (rep--) l[i++] = (uint8_t)v;
                }
            }
            if (build(&lh, l, nl) || build(&dh, l + nl, nd)) return -1;
            if (codes(&s, &lh, &dh)) return -1;
        } else return -1;
        if (s.over * 8 > (uint32_t)s.cnt) return -1; /* read past the end of the input */
    } while (!last);
    return s.out == dlen ? 0 : -1;
}
