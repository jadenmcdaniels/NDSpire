#!/usr/bin/env python3
"""Shared test vector for the ndz suite: a synthetic 0x19234-byte ROM (generator duplicated in vec.h)
packed into tests/suites/ndz/small.ndz. Run from the repo root: python3 tests/suites/ndz/gen_vectors.py"""
import os, sys, struct
sys.path.insert(0, "tools")
import ndz, gamedb


def xs(x):
    x ^= (x << 13) & 0xFFFFFFFF; x ^= x >> 17; x ^= (x << 5) & 0xFFFFFFFF
    return x


VEC_SIZE = 0x19234
VEC_BANNER = 0x2000


def gen_rom():
    r = bytearray(VEC_SIZE)
    x = 0x1234567
    for i in range(VEC_SIZE):
        x = xs(x)
        r[i] = (x >> 24) if (0x8000 <= i < 0x10000 or i % 5 == 0) else (i >> 5) & 255
    x = 0x7654321
    for i in range(0x840):
        x = xs(x); r[VEC_BANNER + i] = (x >> 24) & 0xF if i < 0x240 and i >= 0x220 else (x >> 24)
    r[0x0C:0x10] = b"AMCE"
    r[0x68:0x6C] = struct.pack("<I", VEC_BANNER)
    r[0x80:0x84] = b"\0\0\0\0"
    return bytes(r)


if __name__ == "__main__":
    stream, i = ndz.pack(gen_rom(), gamedb.default_blob())
    open(sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), "small.ndz"), "wb").write(stream)
    print(i)
