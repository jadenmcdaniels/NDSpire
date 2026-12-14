#!/usr/bin/env python3
"""perf/core-stack (DEVNOTES "core-stack"): which OS calls the emulator core can make while it runs on its own stack.

    . "$NSPIRE_TOOLS"; make tns
    python3 tools/cpu/core_stack_audit.py build/tns/nds4nspire.elf build/tns/nds4nspire.map

Roots: every core function whose address is stored in the program's data (virtual functions, tables, the JIT's
helpers: an indirect call may reach any of them) and run_frame (noods_core.cpp, the frame body nds_core_run runs on
the core's stack). From there, every direct call or branch, stopping at the gate (core_stack.h: the --wrap'd library
entries, cs_os_call, cs_leave and the helpers that call through it). Prints the number of functions reached, every
reached function that holds an svc (an Ndless or OS call) with the first path to it, and every reached frontend
function. Exit status 1 when either list is not empty.

A function's side (core / frontend / library) is its object file's, from the link map. Indirect calls to the
frontend's callbacks (rom_read, the log hook, the strip sink, the profiler's clock, the save database) are not seen
here: their call sites go through the gate (CS_OSn) and the suite core_stack checks them at run time.
"""
import bisect
import collections
import re
import struct
import subprocess
import sys

if len(sys.argv) != 3:
    sys.exit(__doc__)
elf, mapf = sys.argv[1:3]
GATE = ('cs_os_call', 'cs_os_call64', 'cs_gate', 'cs_leave', 'cs_leave_on', 'vsnprintf_word', 'vfprintf_word',
        '_ZL11rtcHostTimeP2tm', 'at_exit')
stop = lambda f: f.startswith('__wrap_') or f in GATE

def run(*a):
    return subprocess.run(a, capture_output=True, text=True, check=True).stdout

funcs = {}
for l in run('arm-none-eabi-nm', '-n', '-S', '--defined-only', elf).split('\n'):
    p = l.split()
    if len(p) == 4 and p[2] in 'tTwW':
        funcs[int(p[0], 16)] = p[3]

# the link map's input sections: address range -> object file
ranges = []
lines = open(mapf).read().split('\n')
one = re.compile(r'^ (\.\S+)\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S+)$')
name_only = re.compile(r'^ (\.\S+)$')
rest = re.compile(r'^\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S+)$')
i = 0
while i < len(lines):
    m = one.match(lines[i])
    if m:
        a, s = int(m.group(2), 16), int(m.group(3), 16)
        if s:
            ranges.append((a, a + s, m.group(4)))
    elif name_only.match(lines[i]) and i + 1 < len(lines) and rest.match(lines[i + 1]):
        m = rest.match(lines[i + 1])
        a, s = int(m.group(1), 16), int(m.group(2), 16)
        if s:
            ranges.append((a, a + s, m.group(3)))
        i += 1
    i += 1
ranges.sort()
starts = [r[0] for r in ranges]

def obj_of(a):
    k = bisect.bisect_right(starts, a) - 1
    return ranges[k][2] if k >= 0 and ranges[k][0] <= a < ranges[k][1] else '?'

def side(o):
    if re.search(r'/src/(noods|core|video|prof)/', o):
        return 'core'
    if re.search(r'/src/(app|fe|rom|platform)/|third_party|build/gen', o):
        return 'fe'
    return 'lib'

fside = {f: side(obj_of(a)) for a, f in funcs.items()}

# direct calls and branches, and the functions that hold an svc
edges = collections.defaultdict(set)
svc = set()
cur = None
hdr = re.compile(r'^([0-9a-f]+) <(.+)>:$')
for l in run('arm-none-eabi-objdump', '-d', '--no-show-raw-insn', elf).split('\n'):
    m = hdr.match(l)
    if m:
        cur = m.group(2)
        continue
    if not cur:
        continue
    if re.search(r'\tsvc\b', l):
        svc.add(cur)
    m = re.match(r'^\s*[0-9a-f]+:\s+(b[a-z.]*)\s+([0-9a-f]+)\s+<', l)
    if m:
        t = int(m.group(2), 16)
        if t in funcs and funcs[t] != cur:
            edges[cur].add(funcs[t])

# address-taken functions: a word in an allocated, loaded section equal to a function's address
taken = set()
raw = open(elf, 'rb').read()
for l in run('arm-none-eabi-objdump', '-h', elf).split('\n'):
    p = l.split()
    if len(p) >= 7 and p[0].isdigit():
        name, size, off = p[1], int(p[2], 16), int(p[5], 16)
        if not size or name == '.bss' or name.startswith(('.debug', '.comment', '.ARM')):
            continue
        data = raw[off:off + size]
        for j in range(0, len(data) - 3, 4):
            w = struct.unpack_from('<I', data, j)[0]
            if w in funcs:
                taken.add(funcs[w])

roots = sorted(f for f in taken if fside.get(f) == 'core') + ['run_frame']
parent = {}
seen = set(roots)
todo = collections.deque(roots)
while todo:
    f = todo.popleft()
    if stop(f):
        continue
    for g in edges.get(f, ()):
        if g not in seen:
            seen.add(g)
            parent[g] = f
            todo.append(g)

def path(f):
    p = [f]
    while p[-1] in parent and len(p) < 9:
        p.append(parent[p[-1]])
    return ' <- '.join(p)

bad_svc = sorted(seen & svc)
bad_fe = sorted(f for f in seen if fside.get(f) == 'fe' and not stop(f))
print('core_stack_audit: %d roots (%d address-taken core functions + run_frame), %d functions reached; %d functions '
      'of the program hold an svc, %d of them reached; %d frontend functions reached'
      % (len(roots), len(roots) - 1, len(seen), len(svc), len(bad_svc), len(bad_fe)))
for f in bad_svc:
    print('SVC', path(f))
for f in bad_fe:
    print('FE ', path(f))
sys.exit(1 if bad_svc or bad_fe else 0)
