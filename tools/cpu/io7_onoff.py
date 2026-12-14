#!/usr/bin/env python3
"""jitio7 off / on in one binary (dec05 arm7-io): the ARM7's own rows of the lane's I/O path, model cycles and ms a frame
(drawing = heavy, idle = light), from two context-profile runs of tools/cpu/cpu_ctx_run.sh.

    python3 tools/cpu/io7_onoff.py RUN_OFF RUN_ON [mhz=396]

Rows (ARM7 only: rows the plugin charged to cpu 1, i.e. run while the ARM7's block was the last one):
  C path      stub_mem_slow, stub_slow_exit, jit_c_mem, jit_g_read / write, interp_g_read / write, Memory::readFallback /
              writeFallback / ioRead7 / ioWrite7 (any width), Spu::lateCatchUp
  thunk path  ARENA7 (code in the ARM7 arena outside a block: the thunks), stub_io / stub_io_x, jit_io7_* (the lane's
              register functions), jit_tk_* (the older ones)
  site stubs  stub7_ld* / stub7_st* (the memory stubs a site called before its thunk; shared with every fast access)
own = C path + thunk path + site stubs. Then the ARM7's whole CPU side (every row of cpu 1 whose mechanism is not a
subsystem bucket, cpu_ctx.py's MECH) and the whole frame (every row)."""
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from cpu_ctx import Profile  # noqa: E402

GROUPS = [
    ('C path', re.compile(r'^(stub_mem_slow|stub_slow_exit|jit_c_mem|jit_g_(read|write)|interp_g_(read|write))$'
                          r'|Memory::(readFallback|writeFallback|ioRead7|ioWrite7)|Spu::lateCatchUp')),
    ('thunk path', re.compile(r'^ARENA7$|^stub_io(_x)?$|jit_io7_|^jit_tk_')),
    ('site stubs', re.compile(r'^stub7_(ld|lds|st)(8|16|32)')),
]


def sums(P):
    out = {}
    for cls, i in (('heavy', 5), ('light', 4)):
        fr = P.frames[cls]
        f = {}
        cpu7 = allc = 0
        for cpu, cx, owner, name, light, heavy in P.rows:
            v = heavy if cls == 'heavy' else light
            allc += v[1]
            if cpu != 1:
                continue
            if not P.mech(name).startswith('='):
                cpu7 += v[1]
            for g, r in GROUPS:
                if r.search(name):
                    f[(g, name)] = f.get((g, name), 0) + v[1]
                    break
        fr = fr or 1   # (MKDS's window has no idle frame: its rows are 0)
        out[cls] = (P.frames[cls], {k: v / fr for k, v in f.items()}, cpu7 / fr, allc / fr)
    return out


def main():
    args = [a for a in sys.argv[1:] if '=' not in a]
    mhz = 396.0
    for a in sys.argv[1:]:
        if a.startswith('mhz='):
            mhz = float(a[4:])
    a, b = sums(Profile(args[0])), sums(Profile(args[1]))
    ms = lambda c: c / (mhz * 1000.0)
    for cls, label in (('heavy', 'drawing'), ('light', 'idle')):
        fa, ra, ca, ta = a[cls]
        fb, rb, cb, tb = b[cls]
        if not fa or not fb:
            print('%s frames (%d / %d): none' % (label, fa, fb))
            continue
        print('%s frames (%d / %d): cycles a frame, off -> on' % (label, fa, fb))
        own_a = own_b = 0
        for g, _ in GROUPS:
            keys = sorted({k for k in ra if k[0] == g} | {k for k in rb if k[0] == g}, key=lambda k: -max(ra.get(k, 0), rb.get(k, 0)))
            ga = sum(ra.get(k, 0) for k in keys)
            gb = sum(rb.get(k, 0) for k in keys)
            own_a += ga
            own_b += gb
            print('  %-12s %10.0f -> %10.0f  (%+.3f ms)' % (g, ga, gb, ms(gb - ga)))
            for k in keys:
                x, y = ra.get(k, 0), rb.get(k, 0)
                if max(x, y) >= 500:
                    print('      %-44s %9.0f -> %9.0f  (%+.3f ms)' % (k[1][:44], x, y, ms(y - x)))
        print('  %-12s %10.0f -> %10.0f  (%+.3f ms)' % ('own rows', own_a, own_b, ms(own_b - own_a)))
        print('  %-12s %10.0f -> %10.0f  (%+.3f ms)' % ('ARM7 CPU', ca, cb, ms(cb - ca)))
        print('  %-12s %10.0f -> %10.0f  (%+.3f ms)' % ('whole frame', ta, tb, ms(tb - ta)))


if __name__ == '__main__':
    main()
