#!/usr/bin/env python3
# Written for NDSpire (#115) from the documentation of Python's zlib module.
"""zlib's verdict on the inflate suite's streams: zlib_judge.py STREAMS VERDICTS
STREAMS: per stream its length, the length its output must have (two little-endian words) and its bytes.
VERDICTS: per stream 0 and the CRC-32 of its output, or -1 and 0 (damaged, cut short, or another length)."""
import struct
import sys
import zlib

data = open(sys.argv[1], 'rb').read()
at, out = 0, []
while at < len(data):
    n, want = struct.unpack_from('<II', data, at)
    d = zlib.decompressobj(-15)
    try:
        got = d.decompress(data[at + 8:at + 8 + n], want + 1)
        good = d.eof and len(got) == want
    except zlib.error:
        good = False
    out.append(struct.pack('<iI', 0, zlib.crc32(got)) if good else struct.pack('<iI', -1, 0))
    at += 8 + n
open(sys.argv[2], 'wb').write(b''.join(out))
