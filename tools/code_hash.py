#!/usr/bin/env python3
# Written for NDSpire (#115): src/common/code_hash.h in Python.
"""The numbers by which NDSpire recognises a routine of a game's SDK (src/common/code_hash.h), from its words.

    tools/code_hash.py WORD...            the words in hex, as they lie in memory; "any" for one that is not compared
                                          (a literal, a branch whose target does not matter), "bl" for the call of
                                          OS_DisableInterrupts (jit_tpl_arm.S dis_pos)
    tools/code_hash.py --dump FILE ADDR COUNT [BASE]
                                          the words from a memory dump of your own game (BASE: its first address, default
                                          0x02000000). They are read, never printed.
    tools/code_hash.py --check            this file against the constants the sources hold for a made-up routine

Prints the hash of the first two words, the wildcard mask and the 128 bits, as jit_tpl_arm.S's TPL and ROW lines take them. The words
themselves do not belong in this repository.
"""
import struct
import sys

M = (1 << 64) - 1
PA, PB = 0x100000001B3, 0x10000000157


def mix(h):
    h = ((h ^ h >> 30) * 0xBF58476D1CE4E5B9) & M
    h = ((h ^ h >> 27) * 0x94D049BB133111EB) & M
    return h ^ h >> 31


def word(h, w, prime):
    for k in range(4):
        h = ((h ^ (w >> 8 * k & 0xFF)) * prime) & M
    return h


def head(words):
    r = ((words[0] * 0x9E3779B1 & 0xFFFFFFFF ^ words[1]) * 0x2C1B3C6D) & 0xFFFFFFFF
    return r ^ r >> 15 or 1


def hash128(words):
    """words: ints, None for one left out. Four 32-bit numbers, h0 first."""
    a, b = 0xCBF29CE484222325, 0x6A09E667F3BCC908
    for i, w in enumerate(words):
        if w is None:
            continue
        a = word(((a ^ i) * PA) & M, w, PA)
        b = word(((b ^ i ^ 0xA5) * PB) & M, w, PB)
    a, b = mix(((a ^ len(words)) * PA) & M), mix(((b ^ len(words)) * PB) & M)
    return [a & 0xFFFFFFFF, a >> 32, b & 0xFFFFFFFF, b >> 32]


def show(words, dis):
    mask = sum(1 << i for i, w in enumerate(words) if w is None and i != dis)
    if len(words) < 2 or None in words[:2]:
        sys.exit('the first two words are what a routine is looked up by: they have to be given')
    print('words %d  head 0x%08X  dis_pos %s' % (len(words), head(words), 'TPL_DIS_NONE' if dis is None else dis))
    print('any_lo 0x%08X, any_hi 0x%08X' % (mask & 0xFFFFFFFF, mask >> 32))
    print('hash ' + ', '.join('0x%08X' % h for h in hash128(words)))


def main(argv):
    if argv == ['--check']:   # suite jit_tpl checks the C side against the same numbers
        made_up = [0xE2800001, 0xE2811002, None, 0xE12FFF1E]   # add r0,r0,#1; add r1,r1,#2; (any); bx lr
        assert (head(made_up), hash128(made_up)) == CHECK, (hex(head(made_up)), [hex(h) for h in hash128(made_up)])
        print('code_hash.py --check: OK')
        return 0
    if argv and argv[0] == '--dump' and len(argv) in (4, 5):
        base = int(argv[4], 0) if len(argv) == 5 else 0x02000000
        with open(argv[1], 'rb') as f:
            f.seek(int(argv[2], 0) - base)
            count = int(argv[3], 0)
            data = f.read(4 * count)
        if len(data) != 4 * count:
            sys.exit('the dump ends before the routine')
        show(list(struct.unpack('<%dI' % count, data)), None)
        return 0
    if not argv or argv[0].startswith('-'):
        print(__doc__)
        return 2
    dis = argv.index('bl') if 'bl' in argv else None
    show([None if a in ('any', 'bl') else int(a, 16) for a in argv], dis)
    return 0


CHECK = (0x13D1D294, [0xEA9A99C2, 0xDBF0D4E8, 0xFF578420, 0x4819307F])

if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
