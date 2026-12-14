#!/usr/bin/env python3
"""Symbols for the JIT's arenas in a bench run (they are heap memory, allocated at attach): from the run's "jit: ARMn
... arena ADDR bytes N stubs M" lines, the stubs' copy at the arena's start under the stubs' own names (their offsets
from stub_enter in the ELF), jit9_code / jit7_code from the block area on, and heap_after_jitN at the arena's end.
Printed in `nm -n` form, to be appended to the run's symbols.txt (tools/speed/calc_speed.sh).
  python3 tools/cpu/jit_syms.py RUN_TXT ELF"""
import re, subprocess, sys
run, elf = sys.argv[1], sys.argv[2]
nm = subprocess.run(['arm-none-eabi-nm', '-n', elf], capture_output=True, text=True).stdout.split('\n')
syms = {}
for l in nm:
    p = l.split()
    if len(p) == 3: syms[p[2]] = (int(p[0], 16), p[1])
if 'stub_enter' not in syms or 'jit_stubs_bytes' not in syms: sys.exit(0)
base = syms['stub_enter'][0]
stubs = sorted((a - base, n) for n, (a, t) in syms.items() if t in 'tT' and n.startswith('stub') and a >= base)
for l in open(run, errors='replace'):
    m = re.match(r'jit: ARM([79]) blocks .* arena ([0-9a-f]+) bytes (\d+) stubs (\d+)', l)
    if not m: continue
    cpu, a, size, first = m.group(1), int(m.group(2), 16), int(m.group(3)), int(m.group(4))
    for off, n in stubs:
        if off < first: print('%08x T %s' % (a + off, n))
    print('%08x T jit%s_code' % (a + first, cpu))
    print('%08x T heap_after_jit%s' % (a + size, cpu))
