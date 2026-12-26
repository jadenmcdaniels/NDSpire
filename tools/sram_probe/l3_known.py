#!/usr/bin/env python3
"""l3_known.py DUMP1 DUMP2 [..] > l3_known.h: what level 3's 13 pages hold at power-on, from CX II SRAM dumps (256 KB
each, 0xA4000000 up). A 64-byte block that is the same in every dump is the boot loader's data: its CRC-32 goes into the
table (no byte of it does). A block that differs is power-on noise, another one after every reset: 0, the probe only
watches it. (EXP-0116)"""
import sys, zlib
PAGES = [0x23, 0x27, 0x28, 0x29, 0x2A, 0x34, 0x36, 0x37, 0x38, 0x39, 0x3A, 0x3B, 0x3C]
dumps = [open(p, 'rb').read() for p in sys.argv[1:]]
if len(dumps) < 2 or any(len(d) != 0x40000 for d in dumps): sys.exit(__doc__)
print('/* Made by tools/sram_probe/l3_known.py from %d CX II SRAM dumps: the CRC-32 of each 64-byte block of level 3\'s pages\n'
      ' * that every dump has alike (the boot loader\'s), 0 for one that differs (power-on noise). */' % len(dumps))
print('static const uint32_t l3_known[NPAGES3][64] = {')
for p in PAGES:
    row = []
    for b in range(64):
        x = [d[p * 4096 + b * 64:p * 4096 + b * 64 + 64] for d in dumps]
        row.append(zlib.crc32(x[0]) if all(y == x[0] for y in x) else 0)
    print('    {   /* 0x%08X: %d blocks known */' % (0xA4000000 + p * 4096, sum(r != 0 for r in row)))
    for i in range(0, 64, 8): print('        ' + ' '.join('0x%08xu,' % r for r in row[i:i + 8]))
    print('    },')
print('};')
