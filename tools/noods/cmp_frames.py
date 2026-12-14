#!/usr/bin/env python3
"""Compare internal RGB6 frames: OURS.ppm (headless runner: c6<<2|c6>>4) against REF.ppm (unmodified NooDS's
getFrame: c6*255/63). Both are converted back to 6 bits per channel and compared pixel by pixel; prints
"identical" or the first differences. Exit 0 identical, 1 different, 2 bad input."""
import sys

def read_ppm(path):
    d = open(path, 'rb').read()
    parts = d.split(b'\n', 3)
    if parts[0] != b'P6':
        raise SystemExit('%s: not a P6 ppm' % path)
    w, h = map(int, parts[1].split())
    return w, h, parts[3]

def main():
    if len(sys.argv) != 4 or sys.argv[1] not in ('ours', 'ref'):
        print('usage: cmp_frames.py ours|ref-first OURS.ppm REF.ppm   (first arg: which one the file is: ours|ref)')
        return 2
    wa, ha, a = read_ppm(sys.argv[2])
    wb, hb, b = read_ppm(sys.argv[3])
    if (wa, ha) != (wb, hb) or len(a) != len(b):
        print('size differs'); return 1
    ours_to6 = lambda v: v >> 2
    ref_to6 = {(c6 * 255) // 63: c6 for c6 in range(64)}
    bad = 0
    for i in range(len(a)):
        x = ours_to6(a[i])
        try:
            y = ref_to6[b[i]]
        except KeyError:
            print('reference byte %d at %d is not a 6-bit expansion' % (b[i], i)); return 2
        if x != y:
            if bad < 5:
                print('pixel %d channel %d: ours %d ref %d' % (i // 3, i % 3, x, y))
            bad += 1
    print('identical (%d bytes, 6-bit)' % len(a) if not bad else '%d differing bytes' % bad)
    return 1 if bad else 0

sys.exit(main())
