#!/usr/bin/env python3
"""spu3: two NooDS state files of the same game compared byte for byte: the differing bytes of the main RAM block as
address ranges (gaps under 64 bytes joined), and the count of differing bytes elsewhere in the file.
    state_diff.py ROM A.state B.state
The RAM block is found by the cartridge header the BIOS leaves at 0x027FFE00 (and a copy at 0x027FFA80). Known
sound areas named: the capture units' 2 KB buffers and the SDK capture effect's carries (DEVNOTES, spu3)."""
import sys

KNOWN = {  # game code: (name, lo, hi)
    b"A2DE": [("capture buffers", 0x22884A0, 0x22884A0 + 4096), ("capture effect state", 0x2085638, 0x2085638 + 0xD8)],
    b"AMCE": [("capture buffers", 0x21DA420, 0x21DA420 + 4096), ("capture effect state", 0x216EA84, 0x216EA84 + 0xD8)],
}

def ram_offset(state, header):
    i = state.find(header)
    while i >= 0:
        off = i - 0x3FFE00
        if off >= 0 and state[off + 0x3FFA80: off + 0x3FFA80 + len(header)] == header:
            return off
        i = state.find(header, i + 1)
    return None

def main():
    rom, a, b = sys.argv[1], open(sys.argv[2], "rb").read(), open(sys.argv[3], "rb").read()
    with open(rom, "rb") as f:
        header = f.read(16)
    code = header[12:16]
    if len(a) != len(b):
        print("sizes differ: %d / %d" % (len(a), len(b)))
        return
    off = ram_offset(a, header)
    if off is None or ram_offset(b, header) != off:
        print("no RAM block found")
        return
    ranges, other, last = [], 0, None
    for i in range(len(a)):
        if a[i] == b[i]:
            continue
        if off <= i < off + 0x400000:
            addr = 0x2000000 + i - off
            if ranges and addr - ranges[-1][1] < 64:
                ranges[-1][1] = addr + 1
                ranges[-1][2] += 1
            else:
                ranges.append([addr, addr + 1, 1])
        else:
            other += 1
    known = KNOWN.get(code, [])
    def name(lo, hi):
        for n, klo, khi in known:
            if lo >= klo and hi <= khi:
                return " (" + n + ")"
        return ""
    if not ranges and not other:
        print("identical")
        return
    outside = [r for r in ranges if not name(r[0], r[1])]
    print("%d differing bytes outside the RAM block; RAM: %d ranges, %d outside the known sound areas" % (other, len(ranges), len(outside)))
    for lo, hi, n in ranges[:12]:
        print("  0x%07X-0x%07X %d bytes%s" % (lo, hi, n, name(lo, hi)))
    if len(ranges) > 12:
        print("  ... %d more" % (len(ranges) - 12))

main()
