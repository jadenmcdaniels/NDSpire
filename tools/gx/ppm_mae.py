#!/usr/bin/env python3
"""gx1 phase 2 (tools/gx/gxfast_cmp.sh): DIR/g0_fNNNN.ppm against DIR/g1_fNNNN.ppm for each frame given: the mean
absolute error per screen (0-255 per channel, the 256x192 top and bottom halves of the 256x384 dump), the share of
pixels that differ, and a side-by-side PNG (gxfast=0 left, gxfast=1 right) DIR/cmp_fNNNN.png.
   ppm_mae.py DIR FRAME..."""
import sys, zlib, struct

def ppm(path):
    with open(path, 'rb') as f:
        data = f.read()
    parts, pos = [], 0
    while len(parts) < 4:
        while data[pos:pos + 1].isspace(): pos += 1
        if data[pos:pos + 1] == b'#':
            while data[pos:pos + 1] != b'\n': pos += 1
            continue
        start = pos
        while not data[pos:pos + 1].isspace(): pos += 1
        parts.append(data[start:pos])
    w, h = int(parts[1]), int(parts[2])
    return w, h, data[pos + 1:pos + 1 + w * h * 3]

def png(path, w, h, rgb):
    raw = b''.join(b'\0' + rgb[y * w * 3:(y + 1) * w * 3] for y in range(h))
    def chunk(t, d): return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0)) +
                chunk(b'IDAT', zlib.compress(raw, 6)) + chunk(b'IEND', b''))

d = sys.argv[1]
for fr in sys.argv[2:]:
    try:
        w, h, a = ppm(f'{d}/g0_f{int(fr):04d}.ppm')
        _, _, b = ppm(f'{d}/g1_f{int(fr):04d}.ppm')
    except OSError as e:
        print(f'frame {fr}: missing dump ({e.filename})')
        continue
    out = []
    for name, y0 in (('top', 0), ('bottom', h // 2)):
        lo, hi = y0 * w * 3, (y0 + h // 2) * w * 3
        s = sum(abs(x - y) for x, y in zip(a[lo:hi], b[lo:hi]))
        px = sum(1 for i in range(lo, hi, 3) if a[i:i + 3] != b[i:i + 3])
        out.append(f'{name} MAE {s / (hi - lo):.3f} ({100.0 * px / ((hi - lo) // 3):.2f}% px)')
    side = b''.join(a[y * w * 3:(y + 1) * w * 3] + b[y * w * 3:(y + 1) * w * 3] for y in range(h))
    png(f'{d}/cmp_f{int(fr):04d}.png', 2 * w, h, side)
    print(f'frame {fr}: ' + ', '.join(out))
