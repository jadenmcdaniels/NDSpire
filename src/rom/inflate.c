/* Written for NDSpire (#115) from RFC 1951 (DEFLATE Compressed Data Format Specification version 1.3). */
/* Two-level canonical Huffman tables with a bounds-free fast loop for the interior of a block and a checked tail loop near
 * the ends of either buffer. Every 1-to-15-bit code decodes through the tables without bit-reversing input or leaving the
 * fast loop; short length and distance extra bits are folded into the first-level tables.
 *
 * The RFC speaks of the length of a code and of the length of a match. Here a code has a width, a match has a length. */
#include "inflate.h"
#include <stddef.h>
#include <string.h>

#define LITLEN_BITS 10                          /* 1024 x 2 B = 2 KB primary table (fits ARM926 8 KB D-cache) */
#define DIST_BITS   6                           /* 64 x 4 B = 256 B primary table + 2nd-level subtables */
#define LITLEN_CAP  1376                        /* 1024 + <= 312 canonical worst-case subtable entries (exact max 1336) */
#define DIST_CAP    608                         /* 64 + <= 532 canonical worst-case subtable entries (exact max 596) */

enum {
    MAX_WIDTH = 15,                             /* of a code, in bits (3.2.7) */
    LITLEN_SYMBOLS = 288, DIST_SYMBOLS = 32,    /* as the fixed codes have them (3.2.6) */
    MAX_LITLENS = 286, MAX_DISTS = 30,          /* valid symbols; higher ones in fixed blocks are errors */
    WIDTH_SYMBOLS = 19,                         /* code-width alphabet (3.2.7) */
    END_OF_BLOCK = 256, FIRST_LENGTH = 257,
};

/* ---- RFC 1951 length and distance tables (3.2.5) ---- */

static const uint16_t __attribute__((used)) len_base[29] = {
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
    35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
};
static const uint8_t __attribute__((used)) len_extra[29] = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
    3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
};
static const uint16_t dist_base[30] = {
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
    257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577
};
static const uint8_t dist_extra[30] = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
    7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
};

/* ---- input ---- */

/* The window holds the next 16 + spare bits of the input, the first bit lowest (3.1.1). Filled, spare >= 0 so at least
 * 16 bits are ready (enough for any code, extra bits, or combined code + extra <= 16). Filled by aligned halfwords. */
typedef struct {
    const uint8_t *next, *end;
    uint32_t window;
    int32_t spare;
    int32_t made_up;                            /* zero bits appended behind the end of src */
} bit_reader;

static inline uint32_t load16(const uint8_t *even)
{
    uint16_t v;
    memcpy(&v, __builtin_assume_aligned(even, 2), 2);
    return v;
}

static void open_reader(bit_reader *in, const uint8_t *at, const uint8_t *end)
{
    *in = (bit_reader) { at, end, 0, -16, 0 };
    if (((uintptr_t) at & 1) && at != end) { in->window = *in->next++; in->spare = -8; }
}

static inline void fill_quick(bit_reader *in)
{
    if (in->spare < 0) {
        in->spare += 16;
        in->window |= load16(in->next) << in->spare;
        in->next += 2;
    }
}

static inline void fill(bit_reader *in)
{
    if (in->end - in->next >= 2) fill_quick(in);
    else if (in->spare < 0) {
        in->spare += 16;
        in->made_up += 16;
        if (in->next != in->end) {
            in->window |= (uint32_t) *in->next++ << in->spare;
            in->made_up -= 8;
        }
    }
}

static inline uint32_t peek(const bit_reader *in, uint32_t n) { return in->window & ~(~0u << n); }
static inline void drop(bit_reader *in, uint32_t n) { in->window >>= n; in->spare -= (int32_t) n; }

static inline uint32_t take(bit_reader *in, uint32_t n)
{
    uint32_t v;
    fill(in);
    v = peek(in, n);
    drop(in, n);
    return v;
}

static inline int overdrawn(const bit_reader *in) { return in->made_up > in->spare + 16; }

/* ---- two-level Huffman tables ---- */

/* Compact 16-bit litlen entries (sign-extended to int32_t on load; 2 KB primary table fits ARM926 8 KB D-cache):
 *   >= 0 (bit 15 = 0)        : literal:  bits 8..11 = width (1..10), bits 0..7 = byte
 *   -0x8000..-0x6001 (100..) : direct length (3..255): bits 8..11 = total bits, bits 0..7 = length
 *   -0x6000..-0x4001 (101..) : length + extra (or len 258): bits 8..11 = width, bits 0..4 = sym - 257
 *   -0x4000..-0x1001 (11...) : subtable link: bits 11..13 = sub_bits - 1 (0..4), bits 0..10 = sub_off - 1024
 *   -0x1000..-0x0801         : EOB: bits 0..3 = width
 *   -0x0800                  : invalid
 *
 * 32-bit dist entries:
 *   bit 31 = 0        : direct distance (extra == 0 or pre-expanded): bits 8..23 = distance, bits 0..3 = bits to drop
 *   bits 31..30 = 10  : extra, w + extra <= 16 (1 fill): bits 24..27 = extra, bits 8..23 = base, bits 0..3 = w
 *   bits 31..29 = 110 : extra, w + extra > 16  (2 fills): bits 24..27 = extra, bits 8..23 = base, bits 0..3 = w
 *   bits 31..28 = 1110: subtable: bits 16..23 = sub_mask, bits 0..11 = sub_off
 *   bits 31..28 = 1111: invalid */
enum {
    LL_LEN_DIRECT   = 0x8000,
    LL_LEN_EXTRA    = 0xA000,
    LL_SUB          = 0xC000,
    LL_EOB          = 0xF000,
    LL_INVALID      = 0xF800,
    LL_S_LEN_EXTRA  = -0x6000,
    LL_S_SUB        = -0x4000,
    LL_S_EOB        = -0x1000,
    LL_S_INVALID    = -0x0800,
    TAG_DIST_1FILL  = 0x80000000u,
    TAG_DIST_2FILL  = 0xC0000000u,
    TAG_DIST_SUB    = 0xE0000000u,
    TAG_DIST_INV    = 0xF0000000u,
};

typedef struct {
    int16_t litlen[LITLEN_CAP];
    uint32_t dist[DIST_CAP];
    uint32_t litlens, dists;
    uint8_t width[LITLEN_SYMBOLS + DIST_SYMBOLS];
} tables;

static inline int16_t litlen_raw_entry(uint32_t s, uint32_t w)
{
    if (s < END_OF_BLOCK) return (int16_t) (w << 8 | s);
    if (s == END_OF_BLOCK) return (int16_t) (LL_EOB | w);
    if (s >= MAX_LITLENS) return (int16_t) LL_INVALID;
    uint32_t idx = s - FIRST_LENGTH;
    if (!len_extra[idx] && len_base[idx] <= 255u) return (int16_t) (LL_LEN_DIRECT | w << 8 | len_base[idx]);
    return (int16_t) (LL_LEN_EXTRA | w << 8 | idx);
}

static inline uint32_t dist_raw_entry(uint32_t s, uint32_t w)
{
    if (s >= MAX_DISTS) return TAG_DIST_INV;
    uint32_t ex = dist_extra[s], base = dist_base[s];
    if (!ex) return base << 8 | w;
    uint32_t tag = (w + ex <= 16) ? TAG_DIST_1FILL : TAG_DIST_2FILL;
    return tag | ex << 24 | base << 8 | w;
}

static inline uint32_t next_rev(uint32_t rev, uint32_t w)
{
    uint32_t inv = (~rev) & ((1u << w) - 1u);
    if (!inv) return 0;
    uint32_t bit = 0x80000000u >> __builtin_clz(inv);
    return (rev & (bit - 1u)) | bit;
}

static inline uint32_t subtable_bits(const uint32_t *count, uint32_t w, uint32_t rem, uint32_t root_bits)
{
    uint32_t need = 1u << (MAX_WIDTH - root_bits);
    uint32_t avail = rem;
    for (;;) {
        uint32_t shift = MAX_WIDTH - w;
        uint32_t take_n = need >> shift;
        if (avail >= take_n) return w - root_bits;
        need -= avail << shift;
        w++;
        avail = count[w];
    }
}

/* Returns remaining Kraft space (>= 0), or -1 if oversubscribed. */
static __attribute__((noinline)) int32_t sort_widths(uint32_t *count, uint16_t *sorted, const uint8_t *width,
                                                     uint32_t nsyms, uint32_t *out_used, uint32_t *out_max_w)
{
    uint32_t offs[MAX_WIDTH + 1];
    uint32_t left = 1, used = 0, max_w = 0, s = 0;

    memset(count, 0, (MAX_WIDTH + 1) * sizeof(uint32_t));
    for (; s + 4 <= nsyms; s += 4) {
        uint32_t w0 = width[s], w1 = width[s + 1], w2 = width[s + 2], w3 = width[s + 3];
        count[w0]++;
        count[w1]++;
        count[w2]++;
        count[w3]++;
    }
    for (; s < nsyms; s++) count[width[s]]++;
    for (uint32_t w = 1; w <= MAX_WIDTH; w++) {
        uint32_t c = count[w];
        left = (left << 1) - c;
        if ((int32_t) left < 0) return -1;
        if (c) { used += c; max_w = w; }
    }

    offs[1] = 0;
    for (uint32_t w = 1; w < MAX_WIDTH; w++) offs[w + 1] = offs[w] + count[w];
    for (s = 0; s + 4 <= nsyms; s += 4) {
        uint32_t w0 = width[s], w1 = width[s + 1], w2 = width[s + 2], w3 = width[s + 3];
        if (w0) sorted[offs[w0]++] = (uint16_t) s;
        if (w1) sorted[offs[w1]++] = (uint16_t) (s + 1);
        if (w2) sorted[offs[w2]++] = (uint16_t) (s + 2);
        if (w3) sorted[offs[w3]++] = (uint16_t) (s + 3);
    }
    for (; s < nsyms; s++) {
        uint32_t w = width[s];
        if (w) sorted[offs[w]++] = (uint16_t) s;
    }
    *out_used = used;
    *out_max_w = max_w;
    return (int32_t) left;
}

static inline void fill_i16(int16_t *table, uint32_t rev, uint32_t step, uint32_t root_size, int16_t e)
{
    if (step == root_size) {
        table[rev] = e;
        return;
    }
    uint32_t step2 = step << 1;
    uint32_t i = rev;
    do {
        table[i] = e;
        table[i + step] = e;
        i += step2;
    } while (i < root_size);
}

static __attribute__((noinline)) int build_litlen(int16_t *table, const uint8_t *width, uint32_t nsyms)
{
    uint32_t count[MAX_WIDTH + 1];
    uint16_t sorted[LITLEN_SYMBOLS];
    uint32_t used, max_w;

    int32_t left = sort_widths(count, sorted, width, nsyms, &used, &max_w);
    if (left < 0 || (left != 0 && used != 0 && !(used == 1 && count[1] == 1))) return -1;

    const uint32_t root_size = 1u << LITLEN_BITS;
    const uint32_t root_mask = root_size - 1;
    if (used < 2) {
        for (uint32_t i = 0; i < root_size; i++) table[i] = (int16_t) LL_INVALID;
        if (used == 0) return 0;
    }

    uint32_t rev = 0, sym_i = 0;
    uint32_t w_lim = max_w < LITLEN_BITS ? max_w : LITLEN_BITS;
    for (uint32_t w = 1; w <= w_lim; w++) {
        uint32_t n = count[w];
        if (!n) continue;
        uint32_t step = 1u << w;
        while (n--) {
            uint32_t s = sorted[sym_i++];
            if (s >= FIRST_LENGTH && s < MAX_LITLENS && len_extra[s - FIRST_LENGTH] &&
                w + len_extra[s - FIRST_LENGTH] <= LITLEN_BITS && len_base[s - FIRST_LENGTH] < 227u) {
                uint32_t idx = s - FIRST_LENGTH, ex = len_extra[idx], base = len_base[idx];
                uint32_t tot = w + ex, tstep = 1u << tot, vars = 1u << ex;
                int16_t e = (int16_t) (LL_LEN_DIRECT | tot << 8 | base);
                for (uint32_t x = 0; x < vars; x++, e++)
                    fill_i16(table, rev | (x << w), tstep, root_size, e);
            } else {
                fill_i16(table, rev, step, root_size, litlen_raw_entry(s, w));
            }
            rev = next_rev(rev, w);
        }
    }

    if (max_w <= LITLEN_BITS) return 0;

    uint32_t sub_off = root_size, cur_prefix = ~0u, sub_base = 0, sub_size = 0;
    for (uint32_t w = LITLEN_BITS + 1; w <= max_w; w++) {
        uint32_t rem = count[w];
        if (!rem) continue;
        uint32_t sw = w - LITLEN_BITS, sstep = 1u << sw;
        while (rem) {
            uint32_t prefix = rev & root_mask;
            if (prefix != cur_prefix) {
                uint32_t sb = subtable_bits(count, w, rem, LITLEN_BITS);
                sub_size = 1u << sb;
                if (sub_off + sub_size > LITLEN_CAP) return -1;
                sub_base = sub_off;
                sub_off += sub_size;
                cur_prefix = prefix;
                table[prefix] = (int16_t) (LL_SUB | (sb - 1) << 11 | (sub_base - root_size));
            }
            int16_t e = litlen_raw_entry(sorted[sym_i++], sw);
            int16_t *sub = table + sub_base;
            for (uint32_t i = rev >> LITLEN_BITS; i < sub_size; i += sstep) sub[i] = e;
            rem--;
            rev = next_rev(rev, w);
        }
    }
    return 0;
}

static __attribute__((noinline)) int build_widths(uint32_t *table, const uint8_t *width)
{
    uint32_t count[MAX_WIDTH + 1];
    uint16_t sorted[WIDTH_SYMBOLS];
    uint32_t used, max_w;

    if (sort_widths(count, sorted, width, WIDTH_SYMBOLS, &used, &max_w) != 0) return -1;

    const uint32_t root_size = 1u << 7;
    uint32_t rev = 0, sym_i = 0;
    for (uint32_t w = 1; w <= max_w; w++) {
        uint32_t n = count[w];
        if (!n) continue;
        uint32_t step = 1u << w;
        while (n--) {
            uint32_t e = w << 16 | sorted[sym_i++];
            uint32_t i = rev;
            do { table[i] = e; i += step; } while (i < root_size);
            rev = next_rev(rev, w);
        }
    }
    return 0;
}

static __attribute__((noinline)) int build_dist(uint32_t *table, const uint8_t *width, uint32_t nsyms)
{
    uint32_t count[MAX_WIDTH + 1];
    uint16_t sorted[DIST_SYMBOLS];
    uint32_t used, max_w;

    int32_t left = sort_widths(count, sorted, width, nsyms, &used, &max_w);
    if (left < 0 || (left != 0 && used != 0 && !(used == 1 && count[1] == 1))) return -1;

    const uint32_t root_size = 1u << DIST_BITS;
    const uint32_t root_mask = root_size - 1;
    if (used < 2) {
        for (uint32_t i = 0; i < root_size; i++) table[i] = TAG_DIST_INV;
        if (used == 0) return 0;
    }

    uint32_t rev = 0, sym_i = 0;
    uint32_t w_lim = max_w < DIST_BITS ? max_w : DIST_BITS;
    for (uint32_t w = 1; w <= w_lim; w++) {
        uint32_t n = count[w];
        if (!n) continue;
        uint32_t step = 1u << w;
        while (n--) {
            uint32_t s = sorted[sym_i++];
            if (s < MAX_DISTS && dist_extra[s] && w + dist_extra[s] <= DIST_BITS) {
                uint32_t ex = dist_extra[s], base = dist_base[s];
                uint32_t tot = w + ex, tstep = 1u << tot, vars = 1u << ex;
                uint32_t e = base << 8 | tot;
                for (uint32_t x = 0; x < vars; x++, e += 256u) {
                    uint32_t i = rev | (x << w);
                    do { table[i] = e; i += tstep; } while (i < root_size);
                }
            } else {
                uint32_t e = dist_raw_entry(s, w);
                uint32_t i = rev;
                do { table[i] = e; i += step; } while (i < root_size);
            }
            rev = next_rev(rev, w);
        }
    }

    if (max_w <= DIST_BITS) return 0;

    uint32_t sub_off = root_size, cur_prefix = ~0u, sub_base = 0, sub_size = 0;
    for (uint32_t w = DIST_BITS + 1; w <= max_w; w++) {
        uint32_t rem = count[w];
        if (!rem) continue;
        uint32_t sw = w - DIST_BITS, sstep = 1u << sw;
        while (rem) {
            uint32_t prefix = rev & root_mask;
            if (prefix != cur_prefix) {
                uint32_t sb = subtable_bits(count, w, rem, DIST_BITS);
                sub_size = 1u << sb;
                if (sub_off + sub_size > DIST_CAP) return -1;
                sub_base = sub_off;
                sub_off += sub_size;
                cur_prefix = prefix;
                table[prefix] = TAG_DIST_SUB | (sub_size - 1) << 16 | sub_base;
            }
            uint32_t e = dist_raw_entry(sorted[sym_i++], sw);
            uint32_t *sub = table + sub_base;
            for (uint32_t i = rev >> DIST_BITS; i < sub_size; i += sstep) sub[i] = e;
            rem--;
            rev = next_rev(rev, w);
        }
    }
    return 0;
}

static int make_tables(tables *t)
{
    if (!t->width[END_OF_BLOCK]) return -1;
    if (build_litlen(t->litlen, t->width, t->litlens)) return -1;
    if (build_dist(t->dist, t->width + t->litlens, t->dists)) return -1;
    return 0;
}

/* ---- block headers ---- */

static __attribute__((noinline)) void fixed_widths(tables *t)             /* 3.2.6 */
{
    t->litlens = LITLEN_SYMBOLS;
    t->dists = DIST_SYMBOLS;
    memset(t->width, 8, LITLEN_SYMBOLS);
    memset(t->width + 144, 9, 256 - 144);
    memset(t->width + 256, 7, 280 - 256);
    memset(t->width + LITLEN_SYMBOLS, 5, DIST_SYMBOLS);
}

static __attribute__((noinline)) int read_widths(bit_reader *reader, tables *t)       /* 3.2.7 */
{
    static const uint8_t as_sent[WIDTH_SYMBOLS] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
    uint8_t width[WIDTH_SYMBOLS] = { 0 };
    bit_reader in = *reader;
    uint32_t sent, total, n = 0;

    t->litlens = take(&in, 5) + 257;
    t->dists = take(&in, 5) + 1;
    sent = take(&in, 4) + 4;
    total = t->litlens + t->dists;
    if (t->litlens > MAX_LITLENS || t->dists > MAX_DISTS) return -1;
    for (uint32_t i = 0; i < sent; i++) width[as_sent[i]] = (uint8_t) take(&in, 3);
    _Static_assert(DIST_CAP >= 128, "the distance table also serves the 7-bit code-width alphabet");
    if (build_widths(t->dist, width)) return -1;

    while (n < total) {
        uint32_t entry, s, value = 0, times;
        if (in.end - in.next >= 4) {
            fill_quick(&in);
            entry = t->dist[in.window & 127u];
            drop(&in, entry >> 16);
            s = entry & 255u;
            if (s < 16) { t->width[n++] = (uint8_t) s; continue; }
            fill_quick(&in);
            if (s == 16) {
                if (!n) return -1;
                value = t->width[n - 1];
                times = 3u + (in.window & 3u);
                drop(&in, 2);
            } else if (s == 17) {
                times = 3u + (in.window & 7u);
                drop(&in, 3);
            } else {
                times = 11u + (in.window & 127u);
                drop(&in, 7);
            }
        } else {
            fill(&in);
            entry = t->dist[in.window & 127u];
            drop(&in, entry >> 16);
            s = entry & 255u;
            if (s < 16) { t->width[n++] = (uint8_t) s; continue; }
            if (s == 16) {
                if (!n) return -1;
                value = t->width[n - 1];
                times = 3 + take(&in, 2);
            } else times = s == 17 ? 3 + take(&in, 3) : 11 + take(&in, 7);
        }
        if (times > total - n) return -1;
        uint8_t *dst = t->width + n;
        n += times;
        do *dst++ = (uint8_t) value; while (--times);
    }
    *reader = in;
    return overdrawn(&in) ? -1 : 0;
}

/* ---- match copying ---- */

static inline uint32_t load32(const uint8_t *aligned)
{
    uint32_t v;
    memcpy(&v, __builtin_assume_aligned(aligned, 4), 4);
    return v;
}

static inline void store32(uint8_t *aligned, uint32_t v)
{
    memcpy(__builtin_assume_aligned(aligned, 4), &v, 4);
}

static inline void copy_four(uint8_t *to, const volatile uint8_t *from)
{
    uint32_t a = from[0], b = from[1];
    to[0] = (uint8_t) a; a = from[2];
    to[1] = (uint8_t) b; b = from[3];
    to[2] = (uint8_t) a; to[3] = (uint8_t) b;
}

typedef struct { uint32_t a, b; } u32x2;

static inline void store64(uint8_t *aligned, uint32_t a, uint32_t b)
{
    u32x2 v = { a, b };
    memcpy(__builtin_assume_aligned(aligned, 4), &v, 8);
}

/* Rare match copies out-of-line so fast_block keeps all registers free of spills. */
static __attribute__((noinline, used)) void copy_match_rare(const uint8_t *start, uint8_t *out, uint32_t distance, uint32_t length)
{
    uint8_t *to = out, *stop = out + length;
    if (distance == 1) {
        uint32_t b = to[-1], run = b * 0x01010101u;
        while ((uintptr_t) to & 3) *to++ = (uint8_t) b;
        while (to + 4 < stop) { store64(to, run, run); to += 8; }
        while (to < stop) { store32(to, run); to += 4; }
        return;
    }
    const uint8_t *from = to - distance;
    if (distance >= 4 && (size_t) (from - start) >= 3) {
        while ((uintptr_t) to & 3) *to++ = *from++;
        uint32_t sh = ((uintptr_t) from & 3) * 8, rsh = 32 - sh;
        const uint8_t *p = from - ((uintptr_t) from & 3);
        uint32_t prev = load32(p);
        p += 4;
        do {
            uint32_t cur = load32(p);
            p += 4;
            store32(to, (prev >> sh) | (cur << rsh));
            prev = cur;
            to += 4;
        } while (to < stop);
        return;
    }
    do { copy_four(to, from); to += 4; from += 4; } while (to < stop);
}

static __attribute__((noinline)) void copy_match_exact(uint8_t *out, uint32_t distance, uint32_t length)
{
    const volatile uint8_t *from = out - distance;
    for (; length && ((uintptr_t) out & 3); length--) *out++ = *from++;
    if (distance == 1) {
        uint32_t run = *from * 0x01010101u;
        for (; length >= 4; length -= 4, out += 4) store32(out, run);
    } else if ((distance & 3) == 0) {
        const uint8_t *f = out - distance;
        for (; length >= 4; length -= 4, out += 4, f += 4) store32(out, load32(f));
    } else {
        for (; length >= 4; length -= 4, out += 4) copy_four(out, out - distance);
    }
    for (from = out - distance; length; length--) *out++ = *from++;
}

/* ---- compressed block decode ---- */

enum {
    LITERALS = 6,
    IN_ROOM = 2 * (LITERALS + 5),
    OUT_ROOM = LITERALS + 258 + 8,
};

static inline const uint8_t *rounds_end(const uint8_t *p, const uint8_t *end, int room)
{
    return end - p >= room ? end - room + 1 : p;
}

static inline int32_t litlen_at(const int16_t *litlen, uint32_t win)
{
    /* litlen[win & 0x3FF] by byte offset: saves one shift on ARMv5 LDRSH */
    return *(const int16_t *) ((const uint8_t *) litlen + (win << 1 & ((1u << LITLEN_BITS) - 1) << 1));
}

static inline int32_t litlen_entry(const int16_t *litlen, const bit_reader *in)
{
    return litlen_at(litlen, in->window);
}

#define FAST_FILL() do { if (spare < 0) { spare += 16; win |= load16(p) << spare; p += 2; } } while (0)
#define FAST_DROP(n) do { uint32_t _n = (n); win >>= _n; spare -= (int32_t) _n; } while (0)

#if defined(__arm__) && !defined(__thumb__)

typedef struct {
    const uint8_t *next;       /* +0  */
    const uint8_t *in_stop;    /* +4  */
    uint8_t *out;              /* +8  */
    const uint8_t *out_stop;   /* +12 */
    const uint8_t *start;      /* +16 */
    const int16_t *litlen;     /* +20 */
    uint32_t window;           /* +24 */
    int32_t spare;             /* +28 */
    int32_t done;              /* +32 */
} fast_args;

_Static_assert(offsetof(fast_args, next) == 0 && offsetof(fast_args, in_stop) == 4 &&
               offsetof(fast_args, out) == 8 && offsetof(fast_args, out_stop) == 12 &&
               offsetof(fast_args, start) == 16 && offsetof(fast_args, litlen) == 20 &&
               offsetof(fast_args, window) == 24 && offsetof(fast_args, spare) == 28 &&
               offsetof(fast_args, done) == 32, "fast_args layout matches inflate_fast_arm");
_Static_assert(offsetof(tables, litlen) == 0 && offsetof(tables, dist) == LITLEN_CAP * 2,
               "tables.dist sits directly after tables.litlen");

extern uint8_t *inflate_fast_arm(fast_args *a);

#define INF_STR1(x) #x
#define INF_STR(x) INF_STR1(x)
#define INF_LL_BITS_S  INF_STR(LITLEN_BITS)
#define INF_LL_SIZE_S  INF_STR((1 << LITLEN_BITS))
#define INF_LL_MASK_S  INF_STR((((1 << LITLEN_BITS) - 1) << 1))
#define INF_DIST_OFF_S INF_STR((LITLEN_CAP * 2))
#define INF_D_BITS_S   INF_STR(DIST_BITS)
#define INF_D_MASK_S   INF_STR(((1 << DIST_BITS) - 1))

#define INF_ARM_LIT(cur, nxt, off, exit_lbl)                        \
    "    asrs    r3, " #cur ", #8\n"                                \
    "    bmi     " #exit_lbl "\n"                                   \
    "    subs    r4, r4, r3\n"                                      \
    "    ldrhmi  r2, [r6], #2\n"                                    \
    "    lsr     r5, r5, r3\n"                                      \
    "    addmi   r4, r4, #16\n"                                     \
    "    orrmi   r5, r5, r2, lsl r4\n"                              \
    "    and     " #nxt ", r11, r5, lsl #1\n"                       \
    "    ldrsh   " #nxt ", [r8, " #nxt "]\n"                        \
    "    strb    " #cur ", [r7, #" #off "]\n"

/* Whole-block ARMv5TE interior decoder (equivalent to the portable C fast_block below): keeps every hot value
 * (spare, window, in_next, out, litlen, in_stop, out_stop, lit_mask) in registers across literals, subtables,
 * matches, and inline copies with zero asm/C glue and zero load-use stalls on ldrh / ldr / ldrb. */
__asm__(
    ".pushsection .text.inflate_fast_arm,\"ax\",%progbits\n"
    ".syntax unified\n"
    ".arm\n"
    ".p2align 5\n"
    ".type inflate_fast_arm, %function\n"
    "inflate_fast_arm:\n"
    "    push    {r4-r11, lr}\n"
    "    sub     sp, sp, #12\n"
    "    str     r0, [sp, #0]\n"
    "    ldr     r6, [r0, #0]\n"       /* in_next */
    "    ldr     r9, [r0, #4]\n"       /* in_stop */
    "    ldr     r7, [r0, #8]\n"       /* out */
    "    ldr     r10, [r0, #12]\n"     /* out_stop */
    "    ldr     r1, [r0, #16]\n"      /* start */
    "    ldr     r8, [r0, #20]\n"      /* litlen */
    "    ldr     r5, [r0, #24]\n"      /* window */
    "    ldr     r4, [r0, #28]\n"      /* spare */
    "    str     r1, [sp, #4]\n"
    "    ldr     r11, .Linf_ll_mask\n"
    "    cmp     r4, #0\n"
    "    ldrhlt  r2, [r6], #2\n"
    "    addlt   r4, r4, #16\n"
    "    orrlt   r5, r5, r2, lsl r4\n"
    "    and     r0, r11, r5, lsl #1\n"
    "    ldrsh   r0, [r8, r0]\n"
    "    cmp     r6, r9\n"
    "    cmplo   r7, r10\n"
    "    bhs     .Linf_stop\n"
    ".p2align 5\n"
    ".Linf_loop:\n"
    INF_ARM_LIT(r0, r1, 0, .Linf_match)
    INF_ARM_LIT(r1, r0, 1, .Linf_exit1)
    INF_ARM_LIT(r0, r1, 2, .Linf_exit2)
    INF_ARM_LIT(r1, r0, 3, .Linf_exit3)
    INF_ARM_LIT(r0, r1, 4, .Linf_exit4)
    "    asrs    r3, r1, #8\n"
    "    bmi     .Linf_exit5\n"
    "    subs    r4, r4, r3\n"
    "    ldrhmi  r2, [r6], #2\n"
    "    lsr     r5, r5, r3\n"
    "    addmi   r4, r4, #16\n"
    "    orrmi   r5, r5, r2, lsl r4\n"
    "    and     r0, r11, r5, lsl #1\n"
    "    ldrsh   r0, [r8, r0]\n"
    "    strb    r1, [r7, #5]\n"
    "    add     r7, r7, #6\n"
    "    cmp     r6, r9\n"
    "    cmplo   r7, r10\n"
    "    blo     .Linf_loop\n"
    "    b       .Linf_stop\n"
    ".Linf_exit1:\n"
    "    mov     r0, r1\n"
    "    add     r7, r7, #1\n"
    "    b       .Linf_match\n"
    ".Linf_exit2:\n"
    "    add     r7, r7, #2\n"
    "    b       .Linf_match\n"
    ".Linf_exit3:\n"
    "    mov     r0, r1\n"
    "    add     r7, r7, #3\n"
    "    b       .Linf_match\n"
    ".Linf_exit4:\n"
    "    add     r7, r7, #4\n"
    "    b       .Linf_match\n"
    ".Linf_exit5:\n"
    "    mov     r0, r1\n"
    "    add     r7, r7, #5\n"
    ".Linf_match:\n"
    "    cmn     r0, #0x6000\n"
    "    mov     r3, r0, lsr #8\n"
    "    bge     .Linf_not_direct\n"
    "    and     r3, r3, #15\n"
    "    subs    r4, r4, r3\n"
    "    ldrhmi  r2, [r6], #2\n"
    "    lsr     r5, r5, r3\n"
    "    and     r1, r0, #255\n"       /* length directly (3..255) */
    "    addmi   r4, r4, #16\n"
    "    orrmi   r5, r5, r2, lsl r4\n"
    ".Linf_dist:\n"
    "    add     ip, r8, #" INF_DIST_OFF_S "\n"
    "    and     r2, r5, #" INF_D_MASK_S "\n"
    "    ldr     r0, [ip, r2, lsl #2]\n"
    "    ldr     lr, [sp, #4]\n"       /* start (fills ldr r0 load-use slot) */
    "    cmn     r0, #0x20000000\n"
    "    bhs     .Linf_dist_sub\n"
    ".Linf_dist_have:\n"
    "    cmp     r0, #0\n"
    "    and     r3, r0, #15\n"        /* w (for both direct and extra) */
    "    bge     .Linf_dist_direct\n"  /* fall through on extra (~67% of matches) */
    "    tst     r0, #0x40000000\n"
    "    sub     r4, r4, r3\n"
    "    lsr     r5, r5, r3\n"
    "    bne     .Linf_dist_2fill\n"
    ".Linf_dist_ex_go:\n"
    "    mov     r2, r0, lsl #8\n"
    "    mov     r3, r0, lsr #24\n"
    "    mov     r2, r2, lsr #16\n"    /* base */
    "    and     r3, r3, #15\n"        /* ex */
    "    mvn     ip, #0\n"
    "    bic     ip, r5, ip, lsl r3\n"
    "    subs    r4, r4, r3\n"
    "    ldrhmi  r0, [r6], #2\n"
    "    lsr     r5, r5, r3\n"
    "    add     r2, r2, ip\n"         /* distance = base + extra */
    "    addmi   r4, r4, #16\n"
    "    orrmi   r5, r5, r0, lsl r4\n"
    "    sub     lr, r7, lr\n"
    ".Linf_dist_done:\n"
    "    cmp     lr, r2\n"
    "    blo     .Linf_err\n"
    "    and     r0, r11, r5, lsl #1\n"
    "    tst     r2, #3\n"
    "    ldrsh   r0, [r8, r0]\n"
    "    add     lr, r7, r1\n"         /* lr = out + length */
    "    beq     .Linf_copy_word\n"
    "    cmp     r2, #4\n"
    "    blo     .Linf_copy_rare\n"
    "    cmp     r1, #12\n"
    "    bhi     .Linf_copy_rare\n"
    "    sub     r3, r7, r2\n"
    ".Linf_copy4:\n"
    "    ldrb    r1, [r3]\n"
    "    ldrb    r2, [r3, #1]\n"
    "    ldrb    ip, [r3, #2]\n"
    "    strb    r1, [r7]\n"
    "    ldrb    r1, [r3, #3]\n"
    "    strb    r2, [r7, #1]\n"
    "    add     r3, r3, #4\n"
    "    strb    ip, [r7, #2]\n"
    "    add     r7, r7, #4\n"
    "    strb    r1, [r7, #-1]\n"
    "    cmp     r7, lr\n"
    "    blo     .Linf_copy4\n"
    "    mov     r7, lr\n"
    "    cmp     r6, r9\n"
    "    cmplo   r7, r10\n"
    "    blo     .Linf_loop\n"
    "    b       .Linf_stop\n"
    ".Linf_dist_direct:\n"
    "    subs    r4, r4, r3\n"
    "    ldrhmi  ip, [r6], #2\n"
    "    lsr     r5, r5, r3\n"
    "    mov     r2, r0, lsr #8\n"     /* distance (1 insn, hides ldrhmi!) */
    "    addmi   r4, r4, #16\n"
    "    orrmi   r5, r5, ip, lsl r4\n"
    "    sub     lr, r7, lr\n"
    "    b       .Linf_dist_done\n"
    ".Linf_dist_2fill:\n"
    "    cmp     r4, #0\n"
    "    ldrhlt  ip, [r6], #2\n"
    "    addlt   r4, r4, #16\n"
    "    orrlt   r5, r5, ip, lsl r4\n"
    "    b       .Linf_dist_ex_go\n"
    ".Linf_copy_word:\n"
    "    sub     r3, r7, r2\n"
    "    tst     r7, #3\n"
    "    beq     .Linf_cw_aligned\n"
    ".Linf_cw_align:\n"
    "    ldrb    ip, [r3], #1\n"
    "    add     r7, r7, #1\n"
    "    tst     r7, #3\n"
    "    strb    ip, [r7, #-1]\n"
    "    bne     .Linf_cw_align\n"
    "    cmp     r7, lr\n"
    "    bhs     .Linf_cw_done\n"
    ".Linf_cw_aligned:\n"
    "    cmp     r2, #8\n"
    "    blo     .Linf_cw_1w\n"
    "    sub     ip, lr, #4\n"
    "    cmp     r7, ip\n"
    "    bhs     .Linf_cw_1w\n"
    ".Linf_cw_2w:\n"
    "    ldmia   r3!, {r1, r2}\n"
    "    stmia   r7!, {r1, r2}\n"
    "    cmp     r7, ip\n"
    "    blo     .Linf_cw_2w\n"
    "    cmp     r7, lr\n"
    "    bhs     .Linf_cw_done\n"
    ".Linf_cw_1w:\n"
    "    ldr     r1, [r3], #4\n"
    "    add     r7, r7, #4\n"
    "    str     r1, [r7, #-4]\n"
    "    cmp     r7, lr\n"
    "    blo     .Linf_cw_1w\n"
    ".Linf_cw_done:\n"
    "    mov     r7, lr\n"
    "    cmp     r6, r9\n"
    "    cmplo   r7, r10\n"
    "    blo     .Linf_loop\n"
    "    b       .Linf_stop\n"
    ".Linf_sub_or_eob:\n"
    "    cmn     r0, #0x1000\n"
    "    bge     .Linf_eob_or_inv\n"
    "    subs    r4, r4, #" INF_LL_BITS_S "\n"
    "    ldrhmi  r2, [r6], #2\n"
    "    lsr     r5, r5, #" INF_LL_BITS_S "\n"
    "    mov     r3, r0, lsr #11\n"
    "    addmi   r4, r4, #16\n"
    "    orrmi   r5, r5, r2, lsl r4\n"
    "    and     r3, r3, #7\n"
    "    add     r3, r3, #1\n"
    "    mvn     r2, #0\n"
    "    bic     r2, r5, r2, lsl r3\n"
    "    mov     r0, r0, lsl #21\n"
    "    add     r2, r2, r0, lsr #21\n"
    "    add     r2, r2, #" INF_LL_SIZE_S "\n"
    "    add     r2, r2, r2\n"
    "    ldrsh   r0, [r8, r2]\n"
    "    cmp     r0, #0\n"
    "    blt     .Linf_sub_nonlit\n"
    "    mov     r3, r0, lsr #8\n"
    "    subs    r4, r4, r3\n"
    "    ldrhmi  r2, [r6], #2\n"
    "    lsr     r5, r5, r3\n"
    "    strb    r0, [r7], #1\n"
    "    addmi   r4, r4, #16\n"
    "    orrmi   r5, r5, r2, lsl r4\n"
    "    and     r0, r11, r5, lsl #1\n"
    "    ldrsh   r0, [r8, r0]\n"
    "    cmp     r6, r9\n"
    "    cmplo   r7, r10\n"
    "    blo     .Linf_loop\n"
    "    b       .Linf_stop\n"
    ".Linf_sub_nonlit:\n"
    "    cmn     r0, #0x1000\n"
    "    blt     .Linf_match\n"
    ".Linf_eob_or_inv:\n"
    "    cmn     r0, #0x0800\n"
    "    beq     .Linf_err\n"
    "    and     r3, r0, #15\n"
    "    lsr     r5, r5, r3\n"
    "    sub     r4, r4, r3\n"
    "    ldr     ip, [sp, #0]\n"
    "    mov     r0, #1\n"
    "    str     r0, [ip, #32]\n"
    "    b       .Linf_exit_ok\n"
    ".Linf_not_direct:\n"
    "    cmn     r0, #0x4000\n"
    "    bge     .Linf_sub_or_eob\n"
    "    and     r3, r3, #15\n"
    "    subs    r4, r4, r3\n"
    "    lsr     r5, r5, r3\n"
    "    and     r0, r0, #31\n"
    "    ldr     ip, .Linf_len_extra_ptr\n"
    "    ldrb    r3, [ip, r0]\n"
    "    ldr     ip, .Linf_len_base_ptr\n"
    "    add     r0, r0, r0\n"
    "    ldrh    r1, [ip, r0]\n"
    "    mvn     r2, #0\n"
    "    bic     r2, r5, r2, lsl r3\n"
    "    subs    r4, r4, r3\n"
    "    ldrhmi  r0, [r6], #2\n"
    "    lsr     r5, r5, r3\n"
    "    add     r1, r1, r2\n"
    "    addmi   r4, r4, #16\n"
    "    orrmi   r5, r5, r0, lsl r4\n"
    "    b       .Linf_dist\n"
    ".Linf_dist_sub:\n"
    "    cmn     r0, #0x10000000\n"
    "    beq     .Linf_err\n"
    "    subs    r4, r4, #" INF_D_BITS_S "\n"
    "    ldrhmi  r2, [r6], #2\n"
    "    lsr     r5, r5, #" INF_D_BITS_S "\n"
    "    mov     r3, r0, lsl #4\n"
    "    addmi   r4, r4, #16\n"
    "    orrmi   r5, r5, r2, lsl r4\n"
    "    and     r3, r5, r3, lsr #20\n"
    "    mov     r0, r0, lsl #20\n"
    "    add     r3, r3, r0, lsr #20\n"
    "    ldr     r0, [ip, r3, lsl #2]\n"
    "    cmn     r0, #0x10000000\n"
    "    beq     .Linf_err\n"
    "    b       .Linf_dist_have\n"
    ".Linf_copy_rare:\n"
    "    mov     r3, r1\n"
    "    mov     r1, r7\n"
    "    ldr     r0, [sp, #4]\n"
    "    mov     r7, lr\n"
    "    bl      copy_match_rare\n"
    "    and     r0, r11, r5, lsl #1\n"
    "    ldrsh   r0, [r8, r0]\n"
    "    cmp     r6, r9\n"
    "    cmplo   r7, r10\n"
    "    blo     .Linf_loop\n"
    ".Linf_stop:\n"
    "    ldr     ip, [sp, #0]\n"
    ".Linf_exit_ok:\n"
    "    str     r6, [ip, #0]\n"
    "    str     r7, [ip, #8]\n"
    "    str     r5, [ip, #24]\n"
    "    str     r4, [ip, #28]\n"
    "    mov     r0, r7\n"
    "    add     sp, sp, #12\n"
    "    pop     {r4-r11, pc}\n"
    ".Linf_err:\n"
    "    mov     r0, #0\n"
    "    add     sp, sp, #12\n"
    "    pop     {r4-r11, pc}\n"
    ".p2align 2\n"
    ".Linf_ll_mask:       .word " INF_LL_MASK_S "\n"
    ".Linf_len_extra_ptr: .word len_extra\n"
    ".Linf_len_base_ptr:  .word len_base\n"
    ".size inflate_fast_arm, .-inflate_fast_arm\n"
    ".syntax divided\n"
    ".popsection\n"
);

#undef INF_ARM_LIT
#undef INF_STR1
#undef INF_STR
#undef INF_LL_BITS_S
#undef INF_LL_SIZE_S
#undef INF_LL_MASK_S
#undef INF_DIST_OFF_S
#undef INF_D_BITS_S
#undef INF_D_MASK_S

static inline uint8_t *fast_block(bit_reader *reader, const tables *t, const uint8_t *start,
                                  uint8_t *out, const uint8_t *in_stop, const uint8_t *out_stop, int *done)
{
    fast_args a = { reader->next, in_stop, out, out_stop, start, t->litlen, reader->window, reader->spare, 0 };
    uint8_t *res = inflate_fast_arm(&a);
    if (!res) return NULL;
    reader->next = a.next;
    reader->window = a.window;
    reader->spare = a.spare;
    *done = a.done;
    return res;
}

#else

/* Fast interior loop in its own function: scalar bit-buffer registers (no struct copy), signed int16_t entry tests.
 * Sets *done = 1 if EOB was reached, returns NULL on error. */
static __attribute__((noinline)) uint8_t *fast_block(bit_reader *reader, const tables *t, const uint8_t *start,
                                                     uint8_t *out, const uint8_t *in_stop, const uint8_t *out_stop,
                                                     int *done)
{
    const uint8_t *p = reader->next;
    uint32_t win = reader->window;
    int32_t spare = reader->spare;
    const int16_t *const litlen = t->litlen;
    const uint32_t *const dist = t->dist;

    FAST_FILL();
    int32_t entry = litlen_at(litlen, win);

    while (p < in_stop && out < out_stop) {
        int32_t n = 0;
        for (int i = 0; i < LITERALS; i++) {
            int32_t literal = entry;
            n = entry >> 8;
            if (n < 0) break;
            FAST_DROP((uint32_t) n);
            FAST_FILL();
            entry = litlen_at(litlen, win);
            *out++ = (uint8_t) literal;
        }
        if (n >= 0) continue;

        if (__builtin_expect(entry >= LL_S_SUB, 0)) {
            if (entry < LL_S_EOB) {
                uint32_t sb = (((uint32_t) entry >> 11) & 7u) + 1u;
                FAST_DROP(LITLEN_BITS);
                FAST_FILL();
                entry = litlen[(1u << LITLEN_BITS) + ((uint32_t) entry & 0x7FFu) + (win & ~(~0u << sb))];
                if (entry >= 0) {
                    FAST_DROP((uint32_t) entry >> 8);
                    FAST_FILL();
                    int32_t lit = entry;
                    entry = litlen_at(litlen, win);
                    *out++ = (uint8_t) lit;
                    continue;
                }
                if (entry >= LL_S_EOB) {
                    if (entry == LL_S_INVALID) return NULL;
                    FAST_DROP((uint32_t) entry & 15u);
                    *done = 1;
                    reader->next = p;
                    reader->window = win;
                    reader->spare = spare;
                    return out;
                }
            } else {
                if (entry == LL_S_INVALID) return NULL;
                FAST_DROP((uint32_t) entry & 15u);
                *done = 1;
                reader->next = p;
                reader->window = win;
                reader->spare = spare;
                return out;
            }
        }

        uint32_t length;
        if (__builtin_expect(entry < LL_S_LEN_EXTRA, 1)) {
            length = (uint32_t) entry & 255u;
            FAST_DROP(((uint32_t) entry >> 8) & 15u);
        } else {
            uint32_t idx = (uint32_t) entry & 31u;
            uint32_t ex = len_extra[idx];
            FAST_DROP(((uint32_t) entry >> 8) & 15u);
            length = len_base[idx] + (win & ~(~0u << ex));
            FAST_DROP(ex);
        }
        FAST_FILL();

        uint32_t d = dist[win & ((1u << DIST_BITS) - 1u)];
        if (__builtin_expect(d >= TAG_DIST_SUB, 0)) {
            if (d == TAG_DIST_INV) return NULL;
            FAST_DROP(DIST_BITS);
            FAST_FILL();
            d = dist[(d & 0xFFFu) + (win & ((d >> 16) & 0x1FFu))];
            if (d == TAG_DIST_INV) return NULL;
        }
        uint32_t distance;
        if ((int32_t) d >= 0) {
            distance = d >> 8;
            FAST_DROP(d & 15u);
            FAST_FILL();
        } else {
            distance = (d >> 8) & 0xFFFFu;
            FAST_DROP(d & 15u);
            if (d >= TAG_DIST_2FILL) FAST_FILL();
            uint32_t ex = (d >> 24) & 15u;
            distance += win & ~(~0u << ex);
            FAST_DROP(ex);
            FAST_FILL();
        }

        if (__builtin_expect(distance > (size_t) (out - start), 0)) return NULL;
        entry = litlen_at(litlen, win);
        uint8_t *to = out;
        out += length;
        if ((distance & 3u) == 0) {
            const uint8_t *from = to - distance;
            while ((uintptr_t) to & 3u) *to++ = *from++;
            do { store32(to, load32(from)); from += 4; to += 4; } while (to < out);
        } else if (__builtin_expect(distance < 4u, 0) || __builtin_expect(length > 12u, 0)) {
            copy_match_rare(start, to, distance, length);
        } else {
            const uint8_t *from = to - distance;
            do { copy_four(to, from); to += 4; from += 4; } while (to < out);
        }
    }
    reader->next = p;
    reader->window = win;
    reader->spare = spare;
    return out;
}

#endif

#undef FAST_FILL
#undef FAST_DROP

static __attribute__((noinline)) uint8_t *compressed_block(bit_reader *reader, const tables *t, const uint8_t *start,
                                                           uint8_t *out, const uint8_t *end)
{
    const uint8_t *in_stop = rounds_end(reader->next, reader->end, IN_ROOM);
    const uint8_t *out_stop = rounds_end(out, end, OUT_ROOM);

    if (reader->next < in_stop && out < out_stop) {
        int done = 0;
        out = fast_block(reader, t, start, out, in_stop, out_stop, &done);
        if (!out || done) return out;
    }

    bit_reader in = *reader;
    const int16_t *const litlen = t->litlen;
    const uint32_t *const dist = t->dist;
    for (;;) {
        fill(&in);
        int32_t entry = litlen_entry(litlen, &in);
        uint32_t e = (uint32_t) entry & 0xFFFFu;
        if (e >= LL_SUB && e < LL_EOB) {
            uint32_t sb = ((e >> 11) & 7u) + 1u;
            drop(&in, LITLEN_BITS);
            fill(&in);
            entry = litlen[(1u << LITLEN_BITS) + (e & 0x7FFu) + peek(&in, sb)];
            e = (uint32_t) entry & 0xFFFFu;
        }
        if (entry >= 0) {
            drop(&in, (uint32_t) entry >> 8);
            if (overdrawn(&in) || out == end) return NULL;
            *out++ = (uint8_t) entry;
            continue;
        }
        if (e >= LL_EOB) {
            if (e == LL_INVALID) return NULL;
            drop(&in, e & 15u);
            if (overdrawn(&in)) return NULL;
            break;
        }
        uint32_t length;
        if (e < LL_LEN_EXTRA) {
            length = e & 255u;
            drop(&in, (e >> 8) & 15u);
        } else {
            uint32_t idx = e & 31u;
            uint32_t ex = len_extra[idx];
            drop(&in, (e >> 8) & 15u);
            length = len_base[idx] + peek(&in, ex);
            drop(&in, ex);
        }
        fill(&in);
        uint32_t d = dist[in.window & ((1u << DIST_BITS) - 1)];
        if (d >= TAG_DIST_SUB && d != TAG_DIST_INV) {
            drop(&in, DIST_BITS);
            fill(&in);
            d = dist[(d & 0xFFFu) + (in.window & ((d >> 16) & 0x1FFu))];
        }
        if (d == TAG_DIST_INV) return NULL;
        uint32_t distance;
        if ((int32_t) d >= 0) {
            distance = d >> 8;
            drop(&in, d & 15u);
        } else {
            distance = (d >> 8) & 0xFFFFu;
            drop(&in, d & 15u);
            if (d >= TAG_DIST_2FILL) fill(&in);
            uint32_t ex = (d >> 24) & 15u;
            distance += peek(&in, ex);
            drop(&in, ex);
        }
        if (overdrawn(&in) || distance > (size_t) (out - start) || length > (size_t) (end - out)) return NULL;
        copy_match_exact(out, distance, length);
        out += length;
    }

    *reader = in;
    return out;
}

/* ---- the stream ---- */

static __attribute__((noinline)) uint8_t *stored_block(bit_reader *in, uint8_t *out, const uint8_t *end) /* 3.2.4 */
{
    const uint8_t *at;
    uint32_t length, check;
    if (overdrawn(in)) return NULL;
    at = in->next - (in->spare + 16 - in->made_up) / 8;
    if (in->end - at < 4) return NULL;
    length = at[0] | (uint32_t) at[1] << 8;
    check = at[2] | (uint32_t) at[3] << 8;
    at += 4;
    if ((length ^ check) != 0xFFFF || length > (size_t) (in->end - at) || length > (size_t) (end - out)) return NULL;
    if (length) memcpy(out, at, length);
    open_reader(in, at + length, in->end);
    return out + length;
}

int rom_inflate(const uint8_t *src, uint32_t srclen, uint8_t *dst, uint32_t dstlen)
{
    const uint8_t *end = dst + dstlen;
    uint8_t *out = dst;
    uint32_t last;
    bit_reader in;
    tables t;
    open_reader(&in, src, src + srclen);
    do {                                        /* 3.2.3 */
        uint32_t type;
        last = take(&in, 1);
        type = take(&in, 2);
        if (type == 3) return -1;
        if (type == 0) out = stored_block(&in, out, end);
        else {
            if (type == 1) fixed_widths(&t);
            else if (read_widths(&in, &t)) return -1;
            if (make_tables(&t)) return -1;
            out = compressed_block(&in, &t, dst, out, end);
        }
        if (!out) return -1;
    } while (!last);
    return overdrawn(&in) || out != end ? -1 : 0;
}
