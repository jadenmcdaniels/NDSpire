#!/usr/bin/env python3
"""Print the headless runner's top/bottom frame hashes (FNV-1a over the RGB6 words) of the reference ppm frames:
tools/noods/ref_hashes.py NAME FRAME REF.ppm  ->  "NAME FRAME top=XXXXXXXX bottom=XXXXXXXX"
The reference ppm is unmodified NooDS's getFrame output (c6*255/63 per channel); it is mapped back to 6 bits."""
import sys
name, frame, path = sys.argv[1:4]
d = open(path, 'rb').read().split(b'\n', 3)[3]
inv = {(c * 255) // 63: c for c in range(64)}
def fnv(words):
    h = 2166136261
    for v in words:
        for sh in (0, 8, 16, 24):
            h = ((h ^ ((v >> sh) & 0xFF)) * 16777619) & 0xFFFFFFFF
    return h
words = []
for i in range(0, len(d), 3):
    words.append(inv[d[i]] | inv[d[i + 1]] << 6 | inv[d[i + 2]] << 12)
n = 256 * 192
print('%s %s top=%08x bottom=%08x' % (name, frame, fnv(words[:n]), fnv(words[n:])))
