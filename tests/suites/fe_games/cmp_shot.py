#!/usr/bin/env python3
"""cmp_shot.py SHOT.png HEADLESS.ppm SCREEN X Y: the 256x192 window at (X, Y) of the frontend's 320x240 PNG equals
screen SCREEN (0 top, 1 bottom) of the headless runner's PPM (256x384, 6-bit channels as c6<<2|c6>>4) after the
frontend's RGB6 -> RGB565 -> 8-bit conversion. Prints "same" or "differ N pixels" and exits 0 / 1."""
import struct, sys, zlib

def png(path):
    d = open(path, 'rb').read()
    i, idat, w, h = 8, b'', 0, 0
    while i < len(d):
        n = struct.unpack('>I', d[i:i + 4])[0]
        t = d[i + 4:i + 8]
        if t == b'IHDR': w, h = struct.unpack('>II', d[i + 8:i + 16])
        if t == b'IDAT': idat += d[i + 8:i + 8 + n]
        i += 12 + n
    raw = zlib.decompress(idat)
    rows = [raw[y * (1 + w * 3) + 1:(y + 1) * (1 + w * 3)] for y in range(h)]   # filter 0 only (our writer)
    return w, h, rows

def ppm(path):
    d = open(path, 'rb').read()
    parts = d.split(b'\n', 3)
    w, h = map(int, parts[1].split())
    return w, h, parts[3]

def five(v): c6 = v >> 2; c5 = c6 >> 1; return c5 << 3 | c5 >> 2
def six(v): c6 = v >> 2; return c6 << 2 | c6 >> 4

w, h, rows = png(sys.argv[1])
pw, ph, pix = ppm(sys.argv[2])
scr, X, Y = int(sys.argv[3]), int(sys.argv[4]), int(sys.argv[5])
bad = 0
for y in range(192):
    for x in range(256):
        o = ((scr * 192 + y) * 256 + x) * 3
        want = (five(pix[o]), six(pix[o + 1]), five(pix[o + 2]))
        got = tuple(rows[Y + y][(X + x) * 3:(X + x) * 3 + 3])
        bad += want != got
print('same' if not bad else 'differ %d pixels' % bad)
sys.exit(1 if bad else 0)
