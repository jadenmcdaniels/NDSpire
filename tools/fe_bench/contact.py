#!/usr/bin/env python3
"""contact.py OUT.png COLS SHOT.png...: the frontend's 320x240 PNG shots on one sheet (a 4 px grey gap)."""
import struct, sys, zlib

def rd(p):
    d = open(p, 'rb').read(); i = 8; idat = b''
    while i < len(d):
        n = struct.unpack('>I', d[i:i + 4])[0]; t = d[i + 4:i + 8]
        if t == b'IDAT': idat += d[i + 8:i + 8 + n]
        i += 12 + n
    raw = zlib.decompress(idat)
    return [raw[y * 961 + 1:(y + 1) * 961] for y in range(240)]

out, cols, names = sys.argv[1], int(sys.argv[2]), sys.argv[3:]
rows_n = (len(names) + cols - 1) // cols
W, H = cols * 324 - 4, rows_n * 244 - 4
img = [bytearray(b'\x40' * W * 3) for _ in range(H)]
for k, n in enumerate(names):
    im = rd(n); ox = (k % cols) * 324; oy = (k // cols) * 244
    for y in range(240): img[oy + y][ox * 3:ox * 3 + 960] = im[y]
raw = b''.join(b'\x00' + bytes(r) for r in img)
def ch(t, d): return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
open(out, 'wb').write(b'\x89PNG\r\n\x1a\n' + ch(b'IHDR', struct.pack('>IIBBBBB', W, H, 8, 2, 0, 0, 0)) + ch(b'IDAT', zlib.compress(raw)) + ch(b'IEND', b''))
