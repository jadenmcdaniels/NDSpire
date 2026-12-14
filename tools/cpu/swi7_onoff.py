#!/usr/bin/env python3
# jitswi7 off / on in one binary (dec05 arm7): cycles a frame per class (all, heavy, light) and the C case's rows.
#   python3 tools/cpu/swi7_onoff.py [RUNS_DIR] [PREFIX]   runs PREFIX0-SCENE / PREFIX1-SCENE (scenes tw-fast tw-def nsmb mkds),
#   their logs build/tmp/PREFIXv-SCENE.log for emulated_fps (notes dec05-arm7.md, Commands)
import re, sys, os
R = sys.argv[1] if len(sys.argv) > 1 else 'build/speed-arm/runs'
P = sys.argv[2] if len(sys.argv) > 2 else 'sw'
FN = ['jit_c_fallback', 'jit_sys', 'interp_g_swi', 'HleBios::execute', 'HleBios::swiGetPitchTable',
      'HleBios::swiGetVolumeTable', 'stub_fallback', 'jit7_code', 'stub_run']
def rep(path):
    if not os.path.exists(path): return None
    t = open(path).read()
    m = re.search(r'frames measured; host ARM instructions per DS frame: mean (\d+)', t)
    c = re.search(r'cache model \(.*?\): (\d+) cycles per frame', t)
    n = re.search(r'^(\d+) frames measured', t, re.M)
    rows = {}
    for l in t.splitlines():
        p = l.split()
        if len(p) >= 5 and p[0].isdigit() and '%' in p[1]:
            name = ' '.join(p[4:])
            for f in FN:
                if name.startswith(f): rows[f] = rows.get(f, 0) + int(p[0]) * float(p[2])
    if not (n and m and c): return None
    return int(n.group(1)), int(m.group(1)), int(c.group(1)), rows
for sc in ('tw-fast', 'tw-def', 'nsmb', 'mkds'):
    for part in ('', 'heavy', 'light'):
        a = rep(f'{R}/{P}0-{sc}/{part}/report.txt'.replace('//', '/'))
        b = rep(f'{R}/{P}1-{sc}/{part}/report.txt'.replace('//', '/'))
        if not a or not b: continue
        print(f'{sc:8s} {part or "all":6s} frames {a[0]}: insns {a[1]} -> {b[1]} ({b[1]-a[1]:+d}); cycles {a[2]} -> {b[2]} ({b[2]-a[2]:+d} = {(b[2]-a[2])/396000:+.3f} ms)')
        for f in FN:
            x, y = a[3].get(f, 0), b[3].get(f, 0)
            if x or y: print(f'           {f:28s} cycles {x:10.0f} -> {y:10.0f} ({(y-x)/396000:+.3f} ms)')
    for v in (0, 1):
        try:
            l = [z for z in open(f'build/tmp/{P}{v}-{sc}.log') if 'emulated_fps' in z]
            print('          ', v, re.search(r'emulated_fps=\S+', l[0]).group(0))
        except Exception: pass
