/* Written for NDSpire (#115) from the published constants of FNV-1a and SplitMix64: a routine of a game's SDK is recognised
 * by a hash of its instruction words, so that its words are not in this repository. tools/code_hash.py makes the numbers.
 *
 * code_hash_head: 32 bits of the first two words, to look a routine up (0 is never returned: it ends the tables). Two, because
 * many functions begin with the same one (push {lr}): hardly a block that is none of the routines gets as far as the long
 * hash. Two multiplications, because it is made for one in six of the blocks that the JIT translates. code_hash128: 128 bits over all of the words but those a mask leaves
 * out (literals, branch targets), from two independent streams over the position and the word.
 *
 * CODE_HASH_FN: the functions' attributes, for a file whose code has a fixed place in the link. */
#ifndef CODE_HASH_H
#define CODE_HASH_H
#include <stdint.h>

#ifndef CODE_HASH_FN
#define CODE_HASH_FN __attribute__((cold, unused))
#endif
#define CODE_HASH_NO_POS 0xFFFFu   /* skip_pos: no further word left out */

static CODE_HASH_FN uint64_t code_hash_mix(uint64_t h)
{
    h ^= h >> 30;
    h *= 0xbf58476d1ce4e5b9ULL;
    h ^= h >> 27;
    h *= 0x94d049bb133111ebULL;
    return h ^ (h >> 31);
}
static CODE_HASH_FN uint64_t code_hash_word(uint64_t h, uint32_t w, uint64_t prime)
{
    for (uint32_t k = 0; k < 4; k++) h = (h ^ ((w >> (8u * k)) & 0xFFu)) * prime;
    return h;
}
static CODE_HASH_FN uint32_t code_hash_head(const uint32_t g[2])
{
    uint32_t r = (g[0] * 0x9E3779B1u ^ g[1]) * 0x2C1B3C6Du;
    r ^= r >> 15;
    return r ? r : 1u;
}
/* any_mask: bit i = word i (of the first 64) is not part of it; skip_pos: one more that is not */
static CODE_HASH_FN void code_hash128(const uint32_t *g, uint32_t n, uint64_t any_mask, uint32_t skip_pos, uint32_t out[4])
{
    const uint64_t pa = 0x00000100000001b3ULL, pb = 0x0000010000000157ULL;
    uint64_t ha = 0xcbf29ce484222325ULL, hb = 0x6a09e667f3bcc908ULL;
    for (uint32_t i = 0; i < n; i++) {
        if ((i < 64u && ((any_mask >> i) & 1u)) || i == skip_pos) continue;
        uint32_t w = g[i];
        ha = code_hash_word((ha ^ i) * pa, w, pa);
        hb = code_hash_word((hb ^ (i ^ 0xA5u)) * pb, w, pb);
    }
    ha = code_hash_mix((ha ^ n) * pa);
    hb = code_hash_mix((hb ^ n) * pb);
    out[0] = (uint32_t) ha;
    out[1] = (uint32_t) (ha >> 32);
    out[2] = (uint32_t) hb;
    out[3] = (uint32_t) (hb >> 32);
}
#endif
