/* Written for NDSpire (#115) from RFC 1951 and the interface in src/rom/inflate.h; it holds an encoder, no decoder.
 *
 * inflate: rom_inflate on streams this file writes bit by bit, so that it knows what each has to give:
 *  - stored, fixed and dynamic blocks, alone and mixed, with the input and the output at every byte alignment;
 *  - random complete Huffman codes of up to 15 bits for both alphabets (the suite counts the code lengths it used and wants
 *    every one from 1 to 15 in each, and every count of symbols a head can give), every length symbol and every distance
 *    symbol, all overlapping copies, the last bytes of a page;
 *  - what RFC 1951 does not allow: over-subscribed and incomplete codes, bad counts, repeats and symbols, distances before
 *    the start, a wrong LEN/NLEN, block type 3; and input cut at each byte, output one byte too short or too long;
 *  - on the PC also zlib (Python's, outside the tree) as the judge of thousands of damaged and random streams.
 * Each call has guard bytes around its output. The input lies in a block of its exact size, for the sanitizers. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"
#include "inflate.h"
#include "ndz.h"

/* ---- RFC 1951's tables (3.2.5, 3.2.7) ---- */
/* Each length symbol begins where the lengths of the one before it end; 285 is 258 alone. len_tables fills them */
static uint16_t len_base[29];
static uint8_t len_extra[29];
static void len_tables(void)
{
    uint16_t at = 3;
    for (int s = 0; s < 28; s++) {
        len_extra[s] = (uint8_t) (s < 8 ? 0 : s / 4 - 1);
        len_base[s] = at;
        at = (uint16_t) (at + (1 << len_extra[s]));
    }
    CHECK_EQ_U32(at, 259);                               /* (284 with 31 is 258 too) */
    len_base[28] = 258;
}
static const uint8_t cl_order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
static uint32_t dist_extra(uint32_t s) { return s < 4 ? 0 : s / 2 - 1; }
static uint32_t dist_base(uint32_t s) { return s < 4 ? s + 1 : ((2 + (s & 1)) << dist_extra(s)) + 1; }

/* ---- the writer ---- */
#define OUT_MAX (96u << 10)
#define SRC_MAX (256u << 10)
typedef struct { uint8_t b[SRC_MAX]; uint32_t bits; } writer;
static writer w;
static uint8_t want[OUT_MAX];            /* what the stream gives */
static uint32_t nwant;
static uint32_t used_ll[16], used_d[16]; /* symbols written, by the length of their code */
/* dynamic blocks, by the counts in their heads (3.2.7), less the least ones */
static uint32_t used_hlit[30], used_hdist[30];

typedef struct { uint8_t len[320]; uint16_t code[320]; int n; } huff;

static void start(void) { memset(w.b, 0, (w.bits + 7) / 8); w.bits = 0; nwant = 0; }
static uint32_t nsrc(void) { return (w.bits + 7) / 8; }
static void put(uint32_t v, int n)                       /* a number: its lowest bit first */
{
    for (; n > 0; n--, v >>= 1, w.bits++) w.b[w.bits >> 3] |= (uint8_t) ((v & 1) << (w.bits & 7));
}
static void put_code(const huff *h, int s)               /* a Huffman code: its highest bit first */
{
    for (int i = h->len[s] - 1; i >= 0; i--) put(h->code[s] >> i & 1u, 1);
}
static void number(huff *h)                              /* 3.2.2: codes in the order of length, then symbol */
{
    uint32_t c = 0;
    for (int l = 1; l <= 15; l++, c <<= 1)
        for (int s = 0; s < h->n; s++)
            if (h->len[s] == l) h->code[s] = (uint16_t) c++;
}
static void literal(const huff *ll, uint32_t c) { used_ll[ll->len[c]]++; put_code(ll, (int) c);
    want[nwant++] = (uint8_t) c; }
static void length_distance(const huff *ll, const huff *d, int ls, uint32_t lx, int ds, uint32_t dx)
{
    uint32_t n = len_base[ls] + lx, back = dist_base((uint32_t) ds) + dx;
    used_ll[ll->len[257 + ls]]++; used_d[d->len[ds]]++;
    put_code(ll, 257 + ls); put(lx, len_extra[ls]);
    put_code(d, ds); put(dx, (int) dist_extra((uint32_t) ds));
    for (; n; n--, nwant++) want[nwant] = want[nwant - back];
}
static void match(const huff *ll, const huff *d, uint32_t n, uint32_t back)
{
    int ls = 28, ds = 29;
    if (n < 258) for (ls = 27; len_base[ls] > n; ls--) { }
    while (dist_base((uint32_t) ds) > back) ds--;
    length_distance(ll, d, ls, n - len_base[ls], ds, back - dist_base((uint32_t) ds));
}
static huff fix_ll, fix_d;
static void fixed_codes(void)
{
    for (int s = 0; s < 288; s++) fix_ll.len[s] = s < 144 ? 8 : s < 256 ? 9 : s < 280 ? 7 : 8;
    for (int s = 0; s < 32; s++) fix_d.len[s] = 5;
    fix_ll.n = 288; fix_d.n = 32;
    number(&fix_ll); number(&fix_d);
}
static void block(int final, int type) { put((uint32_t) final, 1); put((uint32_t) type, 2); }
static void stored(int final, const uint8_t *p, uint32_t n)
{
    block(final, 0);
    w.bits = (w.bits + 7) & ~7u;
    put(n, 16); put(~n & 0xFFFF, 16);
    for (uint32_t i = 0; i < n; i++) { put(p[i], 8); want[nwant++] = p[i]; }
}
/* A dynamic block's head. The 19 code length symbols get 13 codes of 4 bits and 6 of 5: a complete code. ops: the code
 * length symbols to write (16-18 followed by their repeat count), ended by 255; NULL: each length as it is */
static void plain_cl(huff *cl) { cl->n = 19; for (int i = 0; i < 19; i++) cl->len[i] = i < 13 ? 4 : 5; }
static void head(int final, const huff *ll, const huff *d, const huff *clp, const uint8_t *ops, int hlit, int hdist)
{
    huff cl;
    int n = 19;
    if (clp) cl = *clp; else plain_cl(&cl);
    number(&cl);
    block(final, 2);
    put((uint32_t) hlit - 257, 5); put((uint32_t) hdist - 1, 5);
    while (n > 4 && !cl.len[cl_order[n - 1]]) n--;
    put((uint32_t) n - 4, 4);
    for (int i = 0; i < n; i++) put(cl.len[cl_order[i]], 3);
    if (ops) {
        for (; *ops != 255; ops++) {
            int s = *ops;
            put_code(&cl, s);
            if (s == 16) put(*++ops - 3u, 2);
            else if (s == 17) put(*++ops - 3u, 3);
            else if (s == 18) put(*++ops - 11u, 7);
        }
        return;
    }
    for (int i = 0; i < hlit; i++) put_code(&cl, ll->len[i]);
    for (int i = 0; i < hdist; i++) put_code(&cl, d->len[i]);
}

/* ---- the calls ---- */
#define GUARD 64u
static uint8_t dstbuf[OUT_MAX + 2 * GUARD + 8];
static int guards_hit;
/* src: its first n bytes alone, in a block of that size (+ the alignment before it) */
static int call(const uint8_t *src, uint32_t n, uint32_t dstlen, uint32_t sal, uint32_t dal, uint8_t **dst)
{
    uint8_t *in = malloc(n + sal + (n + sal == 0)), *out = dstbuf + GUARD + dal;
    int r;
    memcpy(in + sal, src, n);
    memset(out - GUARD, 0xA5, GUARD); memset(out + dstlen, 0xA5, GUARD);
    r = rom_inflate(in + sal, n, out, dstlen);
    for (uint32_t i = 0; i < GUARD; i++) if (out[(int) i - (int) GUARD] != 0xA5 ||
        out[dstlen + i] != 0xA5) { guards_hit++; break; }
    free(in);
    if (dst) *dst = out;
    return r;
}
static int good_at(uint32_t sal, uint32_t dal)
{
    uint8_t *out;
    return call(w.b, nsrc(), nwant, sal, dal, &out) == 0 && !memcmp(out, want, nwant);
}
static int good(void) { return good_at(0, 0); }
static int refused(uint32_t dstlen) { return call(w.b, nsrc(), dstlen, 0, 0, NULL) == -1; }

static uint32_t seed = 0x6D2B79F5u;
static uint32_t rnd(void) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; }
static uint32_t below(uint32_t n) { return (uint32_t) (((uint64_t) rnd() * n) >> 32); }

/* A random complete code over the symbols set in h->len (nonzero): one leaf is split until there are enough. deep: how
 * often (of 8) the deepest leaf is the one to split, which makes long codes */
static void random_code(huff *h, uint32_t deep)
{
    uint8_t leaf[320];
    int n = 0, want_n = 0;
    for (int s = 0; s < h->n; s++) want_n += h->len[s] != 0;
    if (want_n == 1) { for (int s = 0; s < h->n; s++) if (h->len[s]) h->len[s] = 1; number(h); return; }
    leaf[n++] = 0;
    while (n < want_n) {
        int k = (int) below((uint32_t) n);
        if (below(8) < deep) { for (int i = 0; i < n; i++) if (leaf[i] < 15 && (leaf[k] >= 15 || leaf[i] > leaf[k])) k = i; }
        else while (leaf[k] >= 15) k = (k + 1) % n;
        leaf[k]++;
        leaf[n++] = leaf[k];
    }
    for (int s = 0; s < h->n; s++) if (h->len[s]) {
        int k = (int) below((uint32_t) n);
        h->len[s] = leaf[k];
        leaf[k] = leaf[--n];
    }
    number(h);
}

static int longest(const huff *h) { int l = 0; for (int s = 0; s < h->n; s++) if (h->len[s] > l) l = h->len[s]; return l; }

/* ---- valid streams ---- */
static void simple_tests(void)
{
    static const uint8_t hello[] = { 0xcb, 0x48, 0xcd, 0xc9, 0xc9, 0x57, 0xc8, 0x40, 0x27, 0x01 };   /* zlib's */
    uint8_t *out, data[700];
    for (uint32_t i = 0; i < sizeof data; i++) data[i] = (uint8_t) rnd();
    CHECK_EQ_U32(call(hello, sizeof hello, 23, 0, 0, &out), 0);
    CHECK_MEM(out, "hello hello hello hello", 23);
    start(); stored(1, data, 6); CHECK(good());
    start(); stored(1, data, 0); CHECK(good());                                 /* an empty output */
    start(); stored(0, data, 0); stored(0, data, 0); stored(1, data, 1); CHECK(good());
    start(); block(1, 1); put_code(&fix_ll, 256); CHECK(good());
    /* all alignments; stored blocks that begin at */
    for (uint32_t s = 0; s < 4; s++) for (uint32_t d = 0; d < 4; d++) {
        start(); stored(0, data, 201 + s); block(0, 1);                         /* each bit of a byte */
        for (uint32_t k = 0; k < 9 + d; k++) literal(&fix_ll, data[k]);
        match(&fix_ll, &fix_d, 100, 77); put_code(&fix_ll, 256);
        stored(0, data, 333); block(1, 1); match(&fix_ll, &fix_d, 258, 1); put_code(&fix_ll, 256);
        CHECK(good_at(s, d));
    }
    for (int k = 0; k < 8; k++) {
        start(); block(0, 1);
        for (int i = 0; i < k; i++) literal(&fix_ll, 200);                      /* 9 bits each */
        put_code(&fix_ll, 256); stored(1, data, 5);
        CHECK(good());
    }
    /* the longest stored block, and the farthest distance */
    {   uint8_t *big = malloc(65535);
        for (uint32_t i = 0; i < 65535; i++) big[i] = (uint8_t) rnd();
        start(); stored(1, big, 65535); CHECK(good());
        start(); stored(0, big, 32768); block(1, 1); match(&fix_ll, &fix_d, 258, 32768); match(&fix_ll, &fix_d, 3, 32768);
        match(&fix_ll, &fix_d, 200, 24577); put_code(&fix_ll, 256); CHECK(good());
        free(big);
    }
    /* bytes behind the final block are not the decoder's (an .ndz page has none; zlib leaves them alone too) */
    start(); stored(1, data, 9); put(0xFFFFFF, 24); CHECK(good());
}

/* The last bytes of a page: any number of literals, then a match, then up to 3 literals. A decoder that works ahead, or
 * copies more than a byte at a time, must still stay inside the output: exact, and too short for the match by any number of
 * bytes */
static void end_tests(void)
{
    uint32_t bad = 0;
    for (uint32_t lits = 0; lits < 14; lits++) for (uint32_t n = 3; n <= 20; n++) for (uint32_t tail = 0; tail < 4; tail++) {
        uint32_t back = 1 + (lits * 7 + n * 3 + tail) % 37;
        start(); block(1, 1);
        for (uint32_t i = 0; i < 40; i++) literal(&fix_ll, below(256));
        match(&fix_ll, &fix_d, 30, 5);
        for (uint32_t i = 0; i < lits; i++) literal(&fix_ll, 144 + below(112));
        match(&fix_ll, &fix_d, n, back);
        for (uint32_t i = 0; i < tail; i++) literal(&fix_ll, 144 + below(112));
        put_code(&fix_ll, 256);
        if (!good_at(lits & 3, n & 3)) bad++;
        /* (with input behind the stream a decoder may work ahead for longer) */
        for (int i = 0; i < 40; i++) put(0xFF, 8);
        if (!good_at(n & 3, lits & 3)) bad++;
        for (uint32_t k = 1; k <= n + tail; k++) if (call(w.b, nsrc(), nwant - k, 0, k & 3, NULL) != -1) bad++;
    }
    CHECK_EQ_U32(bad, 0);
}

/* every length with every near distance */
static void copy_tests(void)
{
    uint32_t bad = 0;
    for (uint32_t back = 1; back <= 40; back++) for (uint32_t al = 0; al < 4; al++) {
        start(); block(1, 1);
        for (uint32_t i = 0; i < 40 + al; i++) literal(&fix_ll, below(256));
        for (uint32_t n = 3; n <= 258; n++) { match(&fix_ll, &fix_d, n, back); literal(&fix_ll, below(256)); }
        put_code(&fix_ll, 256);
        if (!good_at(al, back & 3)) bad++;
    }
    CHECK_EQ_U32(bad, 0);
    /* every length symbol with every value of its extra bits (284 with 31 is 258, as 285 is), every distance symbol */
    start();
    for (uint32_t i = 0; i < 32768; i++) want[nwant++] = (uint8_t) rnd();
    {   uint8_t *p = malloc(32768);
        memcpy(p, want, 32768); nwant = 0; stored(0, p, 32768); free(p);
    }
    block(1, 1);
    for (int ls = 0; ls < 29; ls++) for (uint32_t x = 0; x < 1u << len_extra[ls]; x++)
        length_distance(&fix_ll, &fix_d, ls, x, (int) (x % 30), dist_extra(x % 30) ? below(1u << dist_extra(x % 30)) : 0);
    for (int ds = 0; ds < 30; ds++) {
        length_distance(&fix_ll, &fix_d, 0, 0, ds, 0);
        length_distance(&fix_ll, &fix_d, 1, 0, ds, (1u << dist_extra((uint32_t) ds)) - 1);
    }
    put_code(&fix_ll, 256);
    CHECK(good());
}

/* The code lengths of a block as code length symbols, with repeats where they fit, now and then; and a random complete code
 * for the symbols that it uses, of up to 7 bits */
static void random_head(int final, const huff *ll, const huff *d, int hlit, int hdist)
{
    static uint8_t ops[1000], len[320];
    huff cl;
    int n = hlit + hdist, k = 0;
    memcpy(len, ll->len, (size_t) hlit); memcpy(len + hlit, d->len, (size_t) hdist);
    memset(&cl, 0, sizeof cl); cl.n = 19;
    for (int i = 0; i < n; ) {
        int run = 1, most, s = len[i];
        while (i + run < n && len[i + run] == s) run++;
        if (s == 0 && run >= 3 && below(8)) {
            most = run > 138 ? 138 : run;
            most = below(3) ? most : 3 + (int) below((uint32_t) most - 2);
            s = most > 10 ? 18 : 17;
        } else if (i && len[i - 1] == s && run >= 3 && below(8)) {
            most = run > 6 ? 6 : run;
            most = 3 + (int) below((uint32_t) most - 2);
            s = 16;
        } else most = 1;
        cl.len[s] = 1; ops[k++] = (uint8_t) s;
        if (s >= 16) ops[k++] = (uint8_t) most;
        i += most;
    }
    ops[k] = 255;
    /* (one code alone is not complete) */
    for (int s = 0, used = 0; s < 19; s++) { used += cl.len[s]; if (s == 18 && used < 2) cl.len[cl.len[0] ? 1 : 0] = 1; }
    do random_code(&cl, below(3)); while (longest(&cl) > 7);
    head(final, ll, d, &cl, ops, hlit, hdist);
}

/* a dynamic block with random codes; n: bytes of output to add, about */
static void random_block(int final, uint32_t n)
{
    huff ll, d;
    uint32_t end = nwant + n, deep = below(9), few = 1 + below(40), nl = 0;
    int lits[256], lens[29], nlen = 0, dists[30], nd = 0, hl, hd;
    int top_len = (int) below(30), top_dist = (int) below(31);                  /* so that every count of symbols comes up */
    memset(&ll, 0, sizeof ll); memset(&d, 0, sizeof d);
    ll.n = 286; d.n = 30;
    for (int s = 0; s < 256; s++) if (rnd() & 1 ? 1 : below(40) < few) { ll.len[s] = 1; lits[nl++] = s; }
    if (!nl) { ll.len[65] = 1; lits[nl++] = 65; }
    ll.len[256] = 1;
    for (int s = 0; s < top_dist; s++) if (below(4) || s == top_dist - 1) { d.len[s] = 1; dists[nd++] = s; }
    for (int s = 0; s < top_len; s++) if (nd && (below(4) || s == top_len - 1)) { ll.len[257 + s] = 1; lens[nlen++] = s; }
    random_code(&ll, deep); if (nd) random_code(&d, below(9));
    for (hl = 286; hl > 257 && !ll.len[hl - 1]; hl--) { }
    for (hd = 30; hd > 1 && !d.len[hd - 1]; hd--) { }
    used_hlit[hl - 257]++; used_hdist[hd - 1]++;
    if (below(4)) random_head(final, &ll, &d, hl, hd); else head(final, &ll, &d, NULL, NULL, hl, hd);
    while (nwant < end) {
        if (nlen && nwant && below(3) == 0) {
            int ls = lens[below((uint32_t) nlen)], ds = dists[below((uint32_t) nd)];
            uint32_t lx = len_extra[ls] ? below(1u << len_extra[ls]) : 0,
                dx = dist_extra((uint32_t) ds) ? below(1u << dist_extra((uint32_t) ds)) : 0;
            if (dist_base((uint32_t) ds) + dx <= nwant) { length_distance(&ll, &d, ls, lx, ds, dx); continue; }
        }
        literal(&ll, (uint32_t) lits[below(nl)]);
    }
    put_code(&ll, 256);
}
static void random_stream(uint32_t size)                 /* about: a match at the end may go over it */
{
    uint8_t raw[300];
    int last = 0;
    start();
    while (!last) {
        uint32_t left = nwant < size ? size - nwant : 1, n = 1 + below(left < 9000 ? left : 9000);
        if (below(6) == 0) {
            if (n > sizeof raw) n = sizeof raw;
            for (uint32_t i = 0; i < n; i++) raw[i] = (uint8_t) rnd();
            last = nwant + n >= size;
            stored(last, raw, n);
        } else {
            last = nwant + n >= size;
            random_block(last, n);
        }
    }
}
static void random_tests(void)
{
    uint32_t bad = 0, missing = 0;
    memset(used_ll, 0, sizeof used_ll); memset(used_d, 0, sizeof used_d);
    for (int i = 0; i < 600; i++) { random_stream(1 + below(20000));
        if (!good_at((uint32_t) i & 3, (uint32_t) i >> 2 & 3)) bad++; }
    CHECK_EQ_U32(bad, 0);
    for (int l = 1; l <= 15; l++) missing += (used_ll[l] < 20) + (used_d[l] < 20);
    for (int i = 0; i < 30; i++) missing += (used_hlit[i] < 5) + (used_hdist[i] < 5);
    CHECK_EQ_U32(missing, 0);                            /* (else the streams above do not test what they are for) */
    printf("  symbols by code length, literal/length:"); for (int l = 1; l <= 15; l++) printf(" %u", (unsigned) used_ll[l]);
    printf("\n  symbols by code length, distance:"); for (int l = 1; l <= 15; l++) printf(" %u", (unsigned) used_d[l]);
    printf("\n");
}

/* one code of each length 1 to 15 (and two of 15) for both alphabets: each length's codes, at each place they may have */
static void long_code_tests(void)
{
    uint32_t bad = 0;
    for (int turn = 0; turn < 16; turn++) {
        huff ll, d;
        memset(&ll, 0, sizeof ll); memset(&d, 0, sizeof d);
        ll.n = 286; d.n = 30;
        for (int i = 0; i < 16; i++) {                   /* 16 symbols: 12 literals, the end and three lengths */
            static const int sym[16] = { 0, 31, 32, 65, 97, 127, 128, 200, 201, 250, 254, 255, 256, 257, 270, 285 };
            int l = (i + turn) % 16 + 1;
            ll.len[sym[i]] = (uint8_t) (l > 15 ? 15 : l);
            d.len[i < 15 ? 2 * i : 29] = (uint8_t) (l > 15 ? 15 : l);
        }
        number(&ll); number(&d);
        start(); head(1, &ll, &d, NULL, NULL, 286, 30);
        for (int r = 0; r < 60; r++) for (int s = 0; s < 256; s++) if (ll.len[s]) literal(&ll, (uint32_t) s);
        for (int s = 0; s < 30; s++) if (d.len[s] && dist_base((uint32_t) s) <= nwant)
            for (int k = 0; k < 29; k++) if (ll.len[257 + k]) { length_distance(&ll, &d, k, 0, s, 0); literal(&ll, 65); }
        put_code(&ll, 256);
        if (!good()) bad++;
        for (uint32_t cut = nsrc() - 40; cut < nsrc(); cut++) if (call(w.b, cut, nwant, 0, 0, NULL) != -1) bad++;
    }
    CHECK_EQ_U32(bad, 0);
}

/* Edge cases that must execute inside the interior fast loop (more than OUT_ROOM bytes left in dst and IN_ROOM in src):
 * matches starting at offset 0..3 of dst, short word-aligned matches at every destination alignment, overlapping distances
 * 5..7 longer than 12 bytes, length 258 via both symbols 284 and 285, and 15-bit distance codes with 13 extra bits. */
static void fast_edge_tests(void)
{
    uint32_t bad = 0;
    for (uint32_t dal = 0; dal < 4; dal++) for (uint32_t lead = 1; lead <= 8; lead++) {
        start(); block(1, 1);
        for (uint32_t i = 0; i < lead; i++) literal(&fix_ll, 0x20 + i);
        /* from - start == 0..3 with distance >= 4 and length > 12 */
        if (lead >= 4) match(&fix_ll, &fix_d, 25, lead);
        /* overlapping distances 5..7 with length > 12 */
        for (uint32_t d = 5; d <= 7; d++) if (nwant >= d) match(&fix_ll, &fix_d, 31, d);
        /* (distance & 3) == 0 with length == 3 at every destination alignment */
        for (uint32_t a = 0; a < 4; a++) {
            literal(&fix_ll, 0x41 + a);
            if (nwant >= 4) match(&fix_ll, &fix_d, 3, 4);
            if (nwant >= 8) {
                match(&fix_ll, &fix_d, 3, 8);
                match(&fix_ll, &fix_d, 20, 8);
            }
        }
        while (nwant < 8) literal(&fix_ll, 0x55);
        /* length 258 via both sym 285 (extra=0) and sym 284 (extra=5, value=31) */
        length_distance(&fix_ll, &fix_d, 28, 0, 3, 0);
        length_distance(&fix_ll, &fix_d, 27, 31, 4, 1);
        /* pad past OUT_ROOM so every match above runs inside the interior fast loop */
        for (uint32_t i = 0; i < 320; i++) literal(&fix_ll, below(256));
        put_code(&fix_ll, 256);
        if (!good_at(lead & 3, dal)) bad++;
    }
    /* 15-bit distance code (dist sym 29, 13 extra bits => 28 bits total) inside the fast loop */
    {   huff ll, d;
        uint8_t *big = malloc(32768);
        for (uint32_t i = 0; i < 32768; i++) big[i] = (uint8_t) rnd();
        memset(&ll, 0, sizeof ll); memset(&d, 0, sizeof d);
        ll.n = 286; d.n = 30;
        ll.len[65] = 1; ll.len[256] = 2; ll.len[257] = 3; ll.len[285] = 3;
        for (int i = 0; i < 15; i++) d.len[i] = (uint8_t) (i + 1);
        d.len[29] = 15;
        number(&ll); number(&d);
        start(); stored(0, big, 32768);
        head(1, &ll, &d, NULL, NULL, 286, 30);
        length_distance(&ll, &d, 0, 0, 29, 8191);        /* distance 32768, 15-bit code + 13 extra */
        length_distance(&ll, &d, 28, 0, 29, 0);          /* distance 24577, length 258 */
        for (int i = 0; i < 15; i++) length_distance(&ll, &d, 0, 0, i, 0);
        for (int i = 0; i < 320; i++) literal(&ll, 65);
        put_code(&ll, 256);
        if (!good_at(1, 3)) bad++;
        free(big);
    }
    CHECK_EQ_U32(bad, 0);
}

/* ---- streams that are not allowed ---- */
static void two(huff *h, int n, int a, int la, int b, int lb)
{
    memset(h, 0, sizeof *h); h->n = n;
    h->len[a] = (uint8_t) la; if (b >= 0) h->len[b] = (uint8_t) lb;
    number(h);
}
static void code_set_tests(void)
{
    huff ll, d, cl;
    /* allowed: no distance code, and one distance code of one bit (3.2.7) */
    two(&ll, 286, 97, 1, 256, 1); two(&d, 30, 0, 0, -1, 0);
    start(); head(1, &ll, &d, NULL, NULL, 257, 1); literal(&ll, 97); literal(&ll, 97); put_code(&ll, 256); CHECK(good());
    /* the highest counts */
    start(); head(1, &ll, &d, NULL, NULL, 286, 30); literal(&ll, 97); put_code(&ll, 256); CHECK(good());
    two(&ll, 286, 256, 1, -1, 0);                        /* the end alone, in one bit */
    start(); head(1, &ll, &d, NULL, NULL, 257, 1); put_code(&ll, 256); CHECK(good());
    memset(&ll, 0, sizeof ll); ll.n = 286; ll.len[97] = 1; ll.len[256] = ll.len[257] = 2; number(&ll);
    two(&d, 30, 0, 1, -1, 0);
    start(); head(1, &ll, &d, NULL, NULL, 258, 1); literal(&ll, 97); match(&ll, &d, 3, 1); put_code(&ll, 256); CHECK(good());
    start(); head(1, &ll, &d, NULL, NULL, 258, 1); literal(&ll, 97); put_code(&ll, 257); put(1, 1); put_code(&ll, 256);
    put(0, 8);
    CHECK(refused(4));                                   /* ... whose other bit stands for nothing */
    two(&d, 30, 0, 0, -1, 0);
    start(); head(1, &ll, &d, NULL, NULL, 258, 1); literal(&ll, 97); put_code(&ll, 257); put(0, 1); put_code(&ll, 256);
    put(0, 8);
    CHECK(refused(4));                                   /* a match without any distance code */
    /* incomplete: distance, literal/length, code length */
    two(&d, 30, 0, 2, -1, 0);
    start(); head(1, &ll, &d, NULL, NULL, 258, 1); literal(&ll, 97); match(&ll, &d, 3, 1); put_code(&ll, 256);
    CHECK(refused(4));
    two(&d, 30, 0, 2, 1, 2);
    start(); head(1, &ll, &d, NULL, NULL, 258, 2); literal(&ll, 97); match(&ll, &d, 3, 1); put_code(&ll, 256);
    CHECK(refused(4));
    two(&d, 30, 0, 0, -1, 0); two(&ll, 286, 97, 2, 256, 2);
    start(); head(1, &ll, &d, NULL, NULL, 257, 1); literal(&ll, 97); put_code(&ll, 256); CHECK(refused(1));
    two(&ll, 286, 97, 15, 256, 1);
    start(); head(1, &ll, &d, NULL, NULL, 257, 1); literal(&ll, 97); put_code(&ll, 256); CHECK(refused(1));
    two(&ll, 286, 97, 1, 256, 1);
    two(&cl, 19, 0, 1, 1, 2);
    start(); head(1, &ll, &d, &cl, NULL, 257, 1); literal(&ll, 97); put_code(&ll, 256); CHECK(refused(1));
    /* over-subscribed, the same three */
    memset(&cl, 0, sizeof cl); cl.n = 19; cl.len[0] = cl.len[1] = cl.len[2] = 1;
    start(); head(1, &ll, &d, &cl, NULL, 257, 1); literal(&ll, 97); put_code(&ll, 256); CHECK(refused(1));
    memset(&d, 0, sizeof d); d.n = 30; d.len[0] = d.len[1] = d.len[2] = 1; number(&d);
    start(); head(1, &ll, &d, NULL, NULL, 257, 3); literal(&ll, 97); put_code(&ll, 256); CHECK(refused(1));
    two(&d, 30, 0, 0, -1, 0);
    ll.len[98] = 15; number(&ll);
    start(); head(1, &ll, &d, NULL, NULL, 257, 1); literal(&ll, 97); put_code(&ll, 256); CHECK(refused(1));
    for (int i = 0; i < 286; i++) ll.len[i] = 8;
    number(&ll);
    start(); head(1, &ll, &d, NULL, NULL, 286, 1); put(0, 64); CHECK(refused(8));
    /* no end of block */
    two(&ll, 286, 97, 1, 98, 1);
    start(); head(1, &ll, &d, NULL, NULL, 257, 1); literal(&ll, 97); put(0, 32); CHECK(refused(1));
    memset(&ll, 0, sizeof ll); ll.n = 286;               /* no code at all */
    start(); head(1, &ll, &d, NULL, NULL, 257, 1); put(0, 32); CHECK(refused(0)); CHECK(refused(1));
}
static void head_tests(void)
{
    huff ll, d;
    two(&ll, 320, 97, 1, 256, 1); two(&d, 32, 0, 0, -1, 0);
    for (int n = 287; n <= 288; n++) {                   /* counts above 286 and 30 */
        start(); head(1, &ll, &d, NULL, NULL, n, 1); literal(&ll, 97); put_code(&ll, 256); CHECK(refused(1)); }
    for (int n = 31; n <= 32; n++) {
        start(); head(1, &ll, &d, NULL, NULL, 257, n); literal(&ll, 97); put_code(&ll, 256); CHECK(refused(1)); }
    {   static const uint8_t ok[] = { 18, 97, 1, 18, 138, 18, 20, 1, 0, 255 };
        static const uint8_t ok17[] = { 17, 10, 17, 3, 18, 84, 1, 18, 138, 17, 10, 17, 10, 1, 0, 255 };
        static const uint8_t first16[] = { 16, 3, 18, 94, 1, 18, 138, 18, 20, 1, 0, 255 };
        static const uint8_t over18[] = { 18, 97, 1, 18, 138, 18, 20, 1, 18, 11, 255 };
        static const uint8_t over17[] = { 18, 97, 1, 18, 138, 18, 20, 1, 17, 3, 255 };
        static const uint8_t over16[] = { 18, 97, 1, 18, 138, 18, 20, 1, 16, 3, 255 };
        static const struct { const uint8_t *ops; int good;
            } t[] = { { ok, 1 }, { ok17, 1 }, { first16, 0 }, { over18, 0 }, { over17, 0 }, { over16, 0 } };
        for (unsigned i = 0; i < sizeof t / sizeof *t; i++) {
            start(); head(1, &ll, &d, NULL, t[i].ops, 257, 1); literal(&ll, 97); put_code(&ll, 256);
            CHECK(t[i].good ? good() : refused(1));
        }
    }
    {   /* a repeat that begins in the literal/length lengths and ends in the distance lengths (3.2.7 allows it) */
        static const uint8_t ops[] = { 18, 97, 2, 18, 138, 18, 20, 2, 16, 6, 255 };
        memset(&ll, 0, sizeof ll); ll.n = 286; ll.len[97] = ll.len[256] = ll.len[257] = ll.len[258] = 2; number(&ll);
        memset(&d, 0, sizeof d); d.n = 30; d.len[0] = d.len[1] = d.len[2] = d.len[3] = 2; number(&d);
        start(); head(1, &ll, &d, NULL, ops, 259, 4); literal(&ll, 97); match(&ll, &d, 4, 1); match(&ll, &d, 3, 4);
        put_code(&ll, 256);
        CHECK(good());
    }
}
static void stream_tests(void)
{
    uint8_t data[300];
    uint32_t bad = 0;
    for (uint32_t i = 0; i < sizeof data; i++) data[i] = (uint8_t) rnd();
    for (int t = 0; t < 2; t++) { start(); block(t, 3); put(0, 29); CHECK(refused(4)); CHECK(refused(0)); }
    for (int s = 286; s <= 287; s++) { start(); block(1, 1); literal(&fix_ll, 97); put_code(&fix_ll, s); put(0, 40);
        CHECK(refused(4)); }
    for (int s = 30; s <= 31; s++) {
        start(); block(1, 1); literal(&fix_ll, 97); put_code(&fix_ll, 257); put_code(&fix_d, s); put(0, 40);
        CHECK(refused(4)); }
    for (uint32_t back = 2; back < 1000; back = back * 3 - 1) {                 /* before the start */
        start(); block(1, 1); literal(&fix_ll, 97); put_code(&fix_ll, 257);
        {   int ds = 29; while (dist_base((uint32_t) ds) > back) ds--;
            put_code(&fix_d, ds); put(back - dist_base((uint32_t) ds), (int) dist_extra((uint32_t) ds)); }
        put_code(&fix_ll, 256); put(0, 32); CHECK(refused(4)); }
    start(); stored(1, data, 6); w.b[3] ^= 1; CHECK(refused(6));                 /* NLEN */
    start(); stored(1, data, 6); w.b[1] ^= 1; CHECK(refused(7));                 /* LEN */
    start(); stored(0, data, 6); CHECK(refused(6));                              /* no final block */
    start(); block(0, 1); literal(&fix_ll, 97); put_code(&fix_ll, 256); CHECK(refused(1));
    CHECK_EQ_U32(call(w.b, 0, 0, 0, 0, NULL), (uint32_t) -1);                    /* no input */
    CHECK_EQ_U32(call(w.b, 0, 10, 0, 0, NULL), (uint32_t) -1);
    /* cut at each byte; a byte of output too few, too many; a match and a stored block over the end */
    for (int i = 0; i < 24; i++) {
        uint32_t k, n;
        random_stream(200 + below(3000)); n = nsrc();
        for (k = 0; k < n; k++) if (call(w.b, k, nwant, k & 3, 0, NULL) != -1) bad++;
        for (k = 1; k < 20; k++) if (!refused(nwant - k) || !refused(nwant + k)) bad++;
        /* the same bytes read on past srclen would be right: nothing behind it may be used */
        for (k = n > 9 ? n - 9 : 0; k < n; k++) if (rom_inflate(w.b, k, dstbuf + GUARD, nwant) != -1) bad++;
    }
    CHECK_EQ_U32(bad, 0);
    start(); stored(1, data, 300); for (uint32_t k = 0; k < 300; k += 7) if (!refused(k)) bad++;
    start(); block(1, 1); literal(&fix_ll, 1); match(&fix_ll, &fix_d, 258, 1); put_code(&fix_ll, 256);
    for (uint32_t k = 0; k < 259; k++) if (!refused(k)) bad++;
    CHECK_EQ_U32(bad, 0);
}

/* ---- real pages: the shared vector small.ndz (tools/ndz.py, zlib), each page also cut and with other lengths ---- */
static int file_read(void *ctx, uint32_t off, void *dst, uint32_t n)
{
    return fseek(ctx, (long) off, SEEK_SET) || fread(dst, 1, n, ctx) != n ? -1 : 0;
}
static void asset_tests(void)
{
    FILE *f = fopen("tests/suites/ndz/small.ndz", "rb");
    uint8_t *page = malloc(NDZ_PAGE), *packed = malloc(NDZ_PAGE), *out;
    uint32_t bad = 0, inflated = 0;
    CHECK(f != NULL);
    if (!f) { free(page); free(packed); return; }
    {   ndz_io io = { file_read, f };
        ndz *z = ndz_open(io);
        CHECK(z != NULL);
        for (uint32_t i = 0; z && i < ndz_get_info(z)->pages; i++) {
            uint32_t off, len;
            if (ndz_page_span(z, i, &off, &len) || ndz_read_page(z, i, page) || ndz_read_raw(z, off, packed,
                len)) { bad++; continue; }
            if (len == NDZ_PAGE) continue;               /* (kept as it is) */
            inflated++;
            for (uint32_t al = 0; al < 4; al++) if (call(packed, len, NDZ_PAGE, al, al ^ 1, &out) || memcmp(out, page,
                NDZ_PAGE)) bad++;
            for (uint32_t k = 1; k < 40 && k < len; k++) if (call(packed, len - k, NDZ_PAGE, 0, 0, NULL) != -1) bad++;
            if (call(packed, len, NDZ_PAGE - 1, 0, 0, NULL) != -1 || call(packed, len, NDZ_PAGE + 1, 0, 0,
                NULL) != -1) bad++;
        }
        ndz_close(z);
    }
    fclose(f);
    CHECK_EQ_U32(bad, 0);
    CHECK(inflated > 0);
    free(page); free(packed);
}

/* ---- zlib as the judge (the PC): damaged and random streams, the same verdict and the same bytes ---- */
#ifndef __arm__
#define DIR NDSPIRE_BUILD_DIR "/tests/inflate"
static uint32_t crc32_of(const uint8_t *p, uint32_t n)
{
    uint32_t c = ~0u;
    while (n--) { c ^= *p++; for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xEDB88320u & (0u - (c & 1))); }
    return ~c;
}
static void zlib_tests(void)
{
    enum { N = 6000 };
    static uint32_t mine[N][2];
    uint32_t ok = 0, differ = 0;
    FILE *f;
    CHECK_EQ_U32(system("mkdir -p " DIR), 0);
    f = fopen(DIR "/streams.bin", "wb");
    CHECK(f != NULL);
    if (!f) return;
    for (int i = 0; i < N; i++) {
        uint32_t n, rec[2];
        uint8_t *out;
        if (i % 4 == 3) { start(); for (int k = 0; k < 300; k++) put(rnd(), 8); nwant = below(700); }    /* random bytes */
        else {
            random_stream(1 + below(1200)); n = nsrc();
            if (i % 4 == 1) for (uint32_t k = 1 + below(3); k; k--) w.b[below(n)] ^= (uint8_t) (1u << below(8));
            /* (most of a head) */
            if (i % 4 == 2) w.b[below(n < 120 ? n : 120)] ^= (uint8_t) (1u << below(8));
        }
        n = nsrc();
        rec[0] = n; rec[1] = nwant;
        fwrite(rec, 4, 2, f); fwrite(w.b, 1, n, f);
        mine[i][0] = (uint32_t) call(w.b, n, nwant, 0, 0, &out);
        mine[i][1] = mine[i][0] ? 0 : crc32_of(out, nwant);
        ok += !mine[i][0];
    }
    fclose(f);
    CHECK_EQ_U32(system("python3 -I tests/suites/inflate/zlib_judge.py " DIR "/streams.bin " DIR "/verdicts.bin"), 0);
    f = fopen(DIR "/verdicts.bin", "rb");
    CHECK(f != NULL);
    if (!f) return;
    for (int i = 0; i < N; i++) {
        uint32_t z[2];
        if (fread(z, 4, 2, f) != 2 || z[0] != mine[i][0] || z[1] != mine[i][1]) {
            if (differ++ < 3) printf("  stream %d: rom_inflate %d, zlib %d\n", i, (int) mine[i][0], (int) z[0]);
        }
    }
    fclose(f);
    CHECK_EQ_U32(differ, 0);
    CHECK(ok > N / 4);
    printf("  zlib as the judge: %d streams, %u good, %u refused, %u verdicts differ\n", N, (unsigned) ok,
        (unsigned) (N - ok), (unsigned) differ);
}
#endif

void suite_run(void)
{
    len_tables();
    fixed_codes();
    simple_tests();
    copy_tests();
    end_tests();
    long_code_tests();
    fast_edge_tests();
    random_tests();
    code_set_tests();
    head_tests();
    stream_tests();
    asset_tests();
#ifndef __arm__
    zlib_tests();
#endif
    CHECK_EQ_U32(guards_hit, 0);
}
