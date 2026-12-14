#!/usr/bin/env python3
"""Instructions handed to the interpreter one at a time ('i' records) and SWIs ('S') a frame, by CPU and
address, with the instruction word read from the guest memory dump (dec05, lane cpuprof).

    python3 tools/cpu/cpu_fallback.py TRACE RUN DUMP  TRACE / DUMP from the -DCPUPROF_TRACE PC build (CPUPROF_DUMP)
"""
import sys, collections, struct
sys.path.insert(0, 'tools/cpu')
import cpu_trace
tr = cpu_trace.Trace(sys.argv[1], sys.argv[2])
dump = open(sys.argv[3], 'rb').read()
regs = []; pos = 0
while pos < len(dump):
    nl = dump.index(b'\n', pos); cpu, addr, ln = dump[pos:nl].split(); regs.append((int(cpu), int(addr, 16), dump[nl + 1:nl + 1 + int(ln)])); pos = nl + 1 + int(ln)
def word(cpu, pc):
    t = pc & 1; pc &= ~1
    for c, a, b in regs:
        if c == cpu and a <= pc < a + len(b):
            return ('%04x' % struct.unpack_from('<H', b, pc - a)[0]) if t else ('%08x' % struct.unpack_from('<I', b, pc - a)[0])
    return '?'
w = tr.w; n = tr.n; cls = tr.cls
fidx = -1; cnt = collections.Counter(); nf = collections.Counter()
for i in range(n):
    x = w[4 * i + 3]; t = x >> 24
    if t == 70:
        fidx += 1
        if fidx < len(cls): nf[cls[fidx]] += 1
    elif (t == 105 or t == 83) and 0 <= fidx < len(cls):
        m = (x >> 16) & 0xFF
        cnt[(cls[fidx], chr(t), m >> 7, w[4 * i], m & 0x1F)] += 1
for fc in (1, 0):
    print('== %s frame: records a frame (type cpu pc mode word)' % ['idle', 'drawing'][fc])
    tot = collections.Counter()
    for k, v in sorted(cnt.items(), key=lambda z: -z[1]):
        if k[0] != fc: continue
        tot[(k[1], k[2])] += v
        if v / nf[fc] >= 0.5:
            print('  %s cpu%d %08x mode %02x %-9s %8.2f' % (k[1], k[2], k[3], k[4], word(k[2], k[3]), v / nf[fc]))
    print('  totals:', ', '.join('%s cpu%d %.1f' % (k[0], k[1], v / nf[fc]) for k, v in sorted(tot.items())))
