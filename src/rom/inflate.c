/* Written for NDSpire (#115) from RFC 1951 (DEFLATE Compressed Data Format Specification version 1.3). */
/* Two ways lead through the data of a block. The quick one looks the next bits up in tables. It works in rounds, and starts
 * one only if both buffers have room for the largest, so that it need not check each byte. The exact one decodes one symbol
 * and checks everything; it does what the tables leave out, long matches, and the last symbols of a page.
 *
 * The RFC speaks of the length of a code and of the length of a match. Here a code has a width, a match has a length. */
#include "inflate.h"
#include <string.h>

enum {
    MAX_WIDTH = 15,                             /* of a code, in bits (3.2.7) */
    LITLEN_SYMBOLS = 288, DIST_SYMBOLS = 32,    /* as the fixed codes have them (3.2.6) */
    MAX_LITLENS = 286, MAX_DISTS = 30,          /* as a dynamic block may have them; symbols from here on mean nothing */
    WIDTH_SYMBOLS = 19,                         /* the alphabet that code widths are written in (3.2.7) */
    END_OF_BLOCK = 256, FIRST_LENGTH = 257,
    LITLEN_INDEX = 10, DIST_INDEX = 7,          /* bits that index the quick tables; more would cost too many cache misses */
};

/* ---- input ---- */

/* The window holds the next 16 + spare bits of the input, the first one lowest (3.1.1). Filled, it has 16 or more: enough
 * for any code, or for any extra bits. It is filled by halfwords from even addresses; the target can load no others. */
typedef struct {
    const uint8_t *next, *end;
    uint32_t window;
    int32_t spare;
    int32_t made_up;                            /* zero bits in the place of input behind the end */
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

/* For when 2 more bytes are there for certain */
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

/* Made-up bits lie behind all real ones. So some were used if fewer are left than were made up. */
static inline int overdrawn(const bit_reader *in) { return in->made_up > in->spare + 16; }

/* ---- codes ---- */

/* 3.2.2 puts narrow codes before wider ones, and gives the codes of one width consecutive values in the order of their
 * symbols. So, read as binary fractions (the first bit of a code is worth a half), the codes divide the range from 0 to 1
 * into pieces that lie in the order (width, symbol). Read the input as such a fraction too: it begins with a code of the
 * first width whose last piece ends above it. Its first bits then are that code, and how far this is from the first code of
 * the same width says how many symbols lie between them. */
typedef struct {
    struct {
        uint32_t end;                           /* of the last piece, in units of 1/65536 */
        int32_t rank;                           /* what to add to a code to get its place in by_rank */
    } of_width[MAX_WIDTH + 2];                  /* (the last one ends above any input, so that a search ends) */
    uint16_t by_rank[LITLEN_SYMBOLS];           /* the symbols in the order of their codes */
} code_book;

static inline uint32_t reverse16(uint32_t v)
{
    v = (v & 0x5555) << 1 | (v >> 1 & 0x5555);
    v = (v & 0x3333) << 2 | (v >> 2 & 0x3333);
    v = (v & 0x0F0F) << 4 | (v >> 4 & 0x0F0F);
    return (v & 0xFF) << 8 | v >> 8;
}

/* Assigns the codes as 3.2.2 does. codes[] gets them the way the input has them, the first bit lowest. Returns how many
 * there are, or -1 if they are too many or too few for their widths. Too few is right in two cases (3.2.7): a single code,
 * of one bit, and no code at all. */
static int assign_codes(code_book *book, uint16_t *codes, const uint8_t *width, uint32_t symbols)
{
    uint32_t count[MAX_WIDTH + 1] = { 0 }, next_code[MAX_WIDTH + 1], code = 0, used = 0;
    for (uint32_t s = 0; s < symbols; s++) count[width[s]]++;
    for (uint32_t w = 1; w <= MAX_WIDTH; w++) {
        code <<= 1;
        next_code[w] = code;
        book->of_width[w].rank = (int32_t) (used - code);
        code += count[w];
        used += count[w];
        if (code > 1u << w) return -1;
        book->of_width[w].end = code << (16 - w);
    }
    book->of_width[MAX_WIDTH + 1].end = ~0u;
    if (code != 1u << MAX_WIDTH && used != 0 && !(used == 1 && count[1] == 1)) return -1;
    for (uint32_t s = 0; s < symbols; s++) {
        uint32_t w = width[s];
        if (!w) continue;
        code = next_code[w]++;
        book->by_rank[(int32_t) code + book->of_width[w].rank] = (uint16_t) s;
        codes[s] = (uint16_t) (reverse16(code) >> (16 - w));
    }
    return (int) used;
}

/* The symbol whose code a filled window begins with, as symbol << 4 | width of the code; 0 if there is none */
static uint32_t find_code(const code_book *book, uint32_t window)
{
    uint32_t input = reverse16(window & 0xFFFF), w = input < book->of_width[8].end ? 1 : 9;
    while (input >= book->of_width[w].end) w++;
    if (w > MAX_WIDTH) return 0;
    return (uint32_t) book->by_rank[(int32_t) (input >> (16 - w)) + book->of_width[w].rank] << 4 | w;
}

/* ---- tables ---- */

/* What a length or distance symbol means (3.2.5): a base, to which the value of some extra bits is added. Packed as
 * base << 16 | number of extra bits << 8, which leaves 8 bits for the width of the symbol's code. */
static inline uint32_t base_of(uint32_t meaning) { return meaning >> 16; }
static inline uint32_t extra_of(uint32_t meaning) { return meaning >> 8 & 255; }

static inline uint32_t length_meaning(uint32_t s)
{
    uint32_t i = s - FIRST_LENGTH, extra = i < 8 ? 0 : i / 4 - 1;
    if (s == MAX_LITLENS - 1) return 258u << 16;
    return (i < 8 ? i + 3 : ((4 + i % 4) << extra) + 3) << 16 | extra << 8;
}

static inline uint32_t distance_meaning(uint32_t s)
{
    uint32_t extra = s < 4 ? 0 : s / 2 - 1;
    return (s < 4 ? s + 1 : ((2 + s % 2) << extra) + 1) << 16 | extra << 8;
}

/* The quick tables have an entry for each value of the next bits.
 * litlen: bits 8-11 tell how many bits of input the symbol takes, its extra bits included. Bits 0-7 are the literal. An
 *         entry for a length is negative; bits 0-7 then are the length - 3, or the symbol - 257 if the index is too short
 *         to have all its bits.
 * dist:   the symbol's meaning | the width of its code. For the widths' own alphabet: symbol << 16 | width.
 * NOT_HERE and 0 send the decoder the exact way: wide codes, the end of the block, and what is an error. */
enum { IS_LENGTH = -0x8000, NOT_HERE = IS_LENGTH + 0xFFF };

typedef struct {
    int16_t litlen[1 << LITLEN_INDEX];
    uint32_t dist[1 << DIST_INDEX];
    code_book litlen_book, dist_book;
    uint32_t litlens, dists;                    /* how many symbols of each alphabet have a width */
    uint8_t width[LITLEN_SYMBOLS + DIST_SYMBOLS];       /* of the litlens, and right behind them of the dists; 0: no code */
} tables;

/* In a complete set of codes, each value of the index either begins with a code or is the beginning of wider ones. So every
 * entry gets written, as the wide codes write theirs too. Sets of less than two codes are not complete and need a start. */
static void index_litlen(tables *t, const uint16_t *codes, int used)
{
    if (used < 2) for (uint32_t i = 0; i < 1 << LITLEN_INDEX; i++) t->litlen[i] = NOT_HERE;
    for (uint32_t s = 0; s < t->litlens; s++) {
        uint32_t w = t->width[s], variants = 1;
        int32_t entry = (int32_t) (w << 8 | s);
        if (!w) continue;
        if (w > LITLEN_INDEX) {
            t->litlen[codes[s] & ((1 << LITLEN_INDEX) - 1)] = NOT_HERE;
            continue;
        }
        if (s == END_OF_BLOCK || s >= MAX_LITLENS) entry = NOT_HERE;
        else if (s >= FIRST_LENGTH) {
            uint32_t meaning = length_meaning(s), bits = w + extra_of(meaning);
            entry = IS_LENGTH + (int32_t) (bits << 8);
            if (bits <= LITLEN_INDEX) {
                variants = 1u << extra_of(meaning);
                entry += (int32_t) base_of(meaning) - 3;
            } else entry += (int32_t) s - FIRST_LENGTH;
        }
        /* the code with each value of its extra bits, and each of these with all that may follow it in the index */
        for (uint32_t x = 0; x < variants; x++, entry++)
            for (uint32_t i = codes[s] | x << w; i < 1 << LITLEN_INDEX; i += variants << w) t->litlen[i] = (int16_t) entry;
    }
}

/* Serves two alphabets: that of the distances, and that of the widths, whose symbols stand for themselves */
enum alphabet { DISTANCES, WIDTHS };
static void index_dist(uint32_t *table, enum alphabet kind, const uint16_t *codes, const uint8_t *width, uint32_t symbols,
                       int used)
{
    if (used < 2) for (uint32_t i = 0; i < 1 << DIST_INDEX; i++) table[i] = 0;
    for (uint32_t s = 0; s < symbols; s++) {
        uint32_t w = width[s], entry = (kind == WIDTHS ? s << 16 : distance_meaning(s)) | w;
        if (!w) continue;
        if (w > DIST_INDEX || s >= MAX_DISTS) entry = 0;
        if (w > DIST_INDEX) w = DIST_INDEX;
        for (uint32_t i = codes[s] & ((1 << DIST_INDEX) - 1); i < 1 << DIST_INDEX; i += 1u << w) table[i] = entry;
    }
}

static int make_tables(tables *t)
{
    uint16_t codes[LITLEN_SYMBOLS];
    int used = assign_codes(&t->litlen_book, codes, t->width, t->litlens);
    if (used < 0 || !t->width[END_OF_BLOCK]) return -1;
    index_litlen(t, codes, used);
    used = assign_codes(&t->dist_book, codes, t->width + t->litlens, t->dists);
    if (used < 0) return -1;
    index_dist(t->dist, DISTANCES, codes, t->width + t->litlens, t->dists, used);
    return 0;
}

/* ---- the head of a block: the widths of its codes ---- */

static void fixed_widths(tables *t)             /* 3.2.6 */
{
    t->litlens = LITLEN_SYMBOLS;
    t->dists = DIST_SYMBOLS;
    memset(t->width, 8, LITLEN_SYMBOLS);
    memset(t->width + 144, 9, 256 - 144);
    memset(t->width + 256, 7, 280 - 256);
    memset(t->width + LITLEN_SYMBOLS, 5, DIST_SYMBOLS);
}

static int read_widths(bit_reader *in, tables *t)       /* 3.2.7 */
{
    static const uint8_t as_sent[WIDTH_SYMBOLS] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
    uint8_t width[WIDTH_SYMBOLS] = { 0 };
    uint16_t codes[WIDTH_SYMBOLS];
    uint32_t sent, total, n = 0;
    int used;
    t->litlens = take(in, 5) + 257;
    t->dists = take(in, 5) + 1;
    sent = take(in, 4) + 4;
    total = t->litlens + t->dists;
    if (t->litlens > MAX_LITLENS || t->dists > MAX_DISTS) return -1;
    for (uint32_t i = 0; i < sent; i++) width[as_sent[i]] = (uint8_t) take(in, 3);
    /* These codes have 7 bits at most, so the table for distances, not in use yet, holds all of them */
    _Static_assert(DIST_INDEX >= 7, "the distance table also serves the alphabet of the widths");
    used = assign_codes(&t->dist_book, codes, width, WIDTH_SYMBOLS);
    if (used < 2) return -1;                    /* (this set has to be complete) */
    index_dist(t->dist, WIDTHS, codes, width, WIDTH_SYMBOLS, used);
    while (n < total) {
        uint32_t entry, s, value = 0, times;
        fill(in);
        entry = t->dist[peek(in, DIST_INDEX)];
        drop(in, entry & 255);
        s = base_of(entry);
        if (s < 16) { t->width[n++] = (uint8_t) s; continue; }
        if (s == 16) {
            if (!n) return -1;
            value = t->width[n - 1];
            times = 3 + take(in, 2);
        } else times = s == 17 ? 3 + take(in, 3) : 11 + take(in, 7);
        if (times > total - n) return -1;
        do t->width[n++] = (uint8_t) value; while (--times);
    }
    return overdrawn(in) ? -1 : 0;
}

/* ---- matches ---- */

static inline uint32_t load32(const uint8_t *aligned)
{
    uint32_t v;
    memcpy(&v, __builtin_assume_aligned(aligned, 4), 4);
    return v;
}

static inline void store32(uint8_t *aligned, uint32_t v) { memcpy(__builtin_assume_aligned(aligned, 4), &v, 4); }

/* Copies 4 bytes one by one. The distance has to be 2 or more: a byte is stored before the one 2 behind it is loaded.
 * (volatile, or the compiler tests each time whether words would do. That costs more than it gains for a few bytes.) */
static inline void copy_four(uint8_t *to, const volatile uint8_t *from)
{
    uint32_t a = from[0], b = from[1];
    to[0] = (uint8_t) a; a = from[2];
    to[1] = (uint8_t) b; b = from[3];
    to[2] = (uint8_t) a; to[3] = (uint8_t) b;
}

/* Any match. It may overlap what it writes, which then repeats itself (3.2.3). In ROM pages most long ones are runs of one
 * byte or lie a multiple of 4 back. Those are stored in words: where a store misses the cache, a byte takes the target as
 * long as a word. */
static void copy_match(uint8_t *out, uint32_t distance, uint32_t length)
{
    const volatile uint8_t *from = out - distance;
    for (; length && ((uintptr_t) out & 3); length--) *out++ = *from++;
    if (distance == 1) {
        uint32_t run = *from * 0x01010101u;
        for (; length >= 4; length -= 4, out += 4) store32(out, run);
    } else if (distance % 4 == 0) {
        for (; length >= 4; length -= 4, out += 4) store32(out, load32(out - distance));
    } else {
        for (; length >= 4; length -= 4, out += 4) copy_four(out, out - distance);
    }
    for (from = out - distance; length; length--) *out++ = *from++;
}

/* ---- the data of a compressed block ---- */

/* A quick round: some literals, then perhaps a short match. The window is filled (by 2 bytes) after each literal and three
 * times in a match. The match is copied in fours, so up to 3 bytes too many get written. Later output covers them. */
enum { LITERALS = 6, SHORT_MATCH = 16, IN_ROOM = 2 * (LITERALS + 3), OUT_ROOM = LITERALS + SHORT_MATCH };
_Static_assert(SHORT_MATCH % 4 == 0, "a short match, copied in fours, has to stay within OUT_ROOM");

/* A round may start at any place before the one returned, which is p itself if there is no room for one */
static inline const uint8_t *rounds_end(const uint8_t *p, const uint8_t *end, int room)
{
    return end - p >= room ? end - room + 1 : p;
}

static inline int32_t litlen_entry(const tables *t, const bit_reader *in)
{
    /* litlen[peek(in, LITLEN_INDEX)], by its offset in bytes: one instruction less on the target */
    return *(const int16_t *) ((const uint8_t *) t->litlen + (in->window << 1 & ((1 << LITLEN_INDEX) - 1) << 1));
}

/* Returns the new end of the output, NULL for an error */
static uint8_t *compressed_block(bit_reader *reader, const tables *t, const uint8_t *start, uint8_t *out, const uint8_t *end)
{
    bit_reader in = *reader;                    /* (a copy, which can live in registers) */
    const uint8_t *in_stop = rounds_end(in.next, in.end, IN_ROOM), *out_stop = rounds_end(out, end, OUT_ROOM);
    for (;;) {
        uint32_t length = 0, distance = 0, found;
        int32_t entry;
        fill(&in);
        entry = litlen_entry(t, &in);           /* (always that of the present window) */
        /* The quick way. No calls in here: they would cost the registers. It ends with length 0 if a new symbol is next,
         * with a length and distance 0 if a distance is next, and with both if only the copy is left to do. */
        while (in.next < in_stop && out < out_stop) {
            uint32_t d, bits;
            int32_t n = 0;
            for (int i = 0; i < LITERALS; i++) {
                int32_t literal = entry;
                n = entry >> 8;
                if (n < 0) break;
                drop(&in, (uint32_t) n);
                fill_quick(&in);
                entry = litlen_entry(t, &in);   /* before the store, as the target has to wait for what it loads */
                *out++ = (uint8_t) literal;
            }
            if (n >= 0) continue;
            if (entry == NOT_HERE) break;
            bits = (uint32_t) n & 15;
            length = (uint32_t) (entry & 255) + 3;
            if (bits > LITLEN_INDEX) {          /* 15 at most, so the window has them all */
                uint32_t meaning = length_meaning((uint32_t) (entry & 255) + FIRST_LENGTH);
                length = base_of(meaning) + (peek(&in, bits) >> (bits - extra_of(meaning)));
            }
            drop(&in, bits);
            fill_quick(&in);
            d = t->dist[peek(&in, DIST_INDEX)];
            if (!d) { distance = 0; break; }
            drop(&in, d & 255);
            fill_quick(&in);
            distance = base_of(d) + peek(&in, extra_of(d));
            drop(&in, extra_of(d));
            fill_quick(&in);
            if (distance > (size_t) (out - start)) return NULL;
            if (__builtin_expect(distance == 1, 0) || __builtin_expect(length > SHORT_MATCH, 0)) break;
            entry = litlen_entry(t, &in);
            {
                const uint8_t *from = out - distance;
                uint8_t *to = out;
                out += length;
                do { copy_four(to, from); to += 4; from += 4; } while (to < out);
            }
            length = 0;
        }
        /* The exact way: one symbol, or the rest of one */
        if (!length) {
            if (entry >= 0) found = (uint32_t) (entry & 255) << 4 | (uint32_t) entry >> 8;
            else found = find_code(&t->litlen_book, in.window);
            if (!found || found >> 4 >= MAX_LITLENS) return NULL;
            drop(&in, found & 15);
            if (overdrawn(&in)) return NULL;
            if (found >> 4 == END_OF_BLOCK) break;
            if (found >> 4 < END_OF_BLOCK) {
                if (out == end) return NULL;
                *out++ = (uint8_t) (found >> 4);
                continue;
            }
            found = length_meaning(found >> 4);
            length = base_of(found) + take(&in, extra_of(found));
            distance = 0;
            fill(&in);
        }
        if (!distance) {
            found = find_code(&t->dist_book, in.window);
            if (!found || found >> 4 >= MAX_DISTS) return NULL;
            drop(&in, found & 15);
            found = distance_meaning(found >> 4);
            distance = base_of(found) + take(&in, extra_of(found));
        }
        if (overdrawn(&in) || distance > (size_t) (out - start) || length > (size_t) (end - out)) return NULL;
        copy_match(out, distance, length);
        out += length;
    }
    *reader = in;
    return out;
}

/* ---- the stream ---- */

static uint8_t *stored_block(bit_reader *in, uint8_t *out, const uint8_t *end)      /* 3.2.4 */
{
    const uint8_t *at;
    uint32_t length, check;
    if (overdrawn(in)) return NULL;
    at = in->next - (in->spare + 16 - in->made_up) / 8;         /* whole bytes go back; the bits before them are skipped */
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
