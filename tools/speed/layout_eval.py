#!/usr/bin/env python3
"""perf/layout: price a code layout before building it. Links the calibration model's objects with another ordering
file (no compile: the objects of `make calib-model` as they are), maps every input section of the traced ELF to its
address in the new link, and replays instruction-fetch traces (the plugin's itrace=, tools/calc_speed/arm926.c) through
the plugin's instruction cache at the new addresses (build/sim/layout_sim, from tools/speed/layout_sim.c).
  python3 tools/speed/layout_eval.py [-v] [--keep DIR] BASE_MAP ORDERING.ld... -- TRACE...
  python3 tools/speed/layout_eval.py --map ORDERING.ld RUN_DIR|ELF BASE_MAP
BASE_MAP: the link map of the ELF the traces were made with: --map relinks with that ELF's ordering file and writes the
map, after checking that the relink's .text is the ELF's. Prints one line per ordering: per trace, the change of the instruction fills' and the TLB
walks' time a frame (ms at 396 MHz; a line 110 cycles, from on-chip memory 23, and the TLB's costs as tools/calib/measured_timings.txt)
from the traced layout to the new one, the first traced frame left out (the replay starts with an empty cache); -v adds per trace the misses a frame
(slow/fast) and TLB misses (instruction/data) the plugin counted, the replay at the traced layout (its check) and the
new layout's. --keep DIR leaves the
links there.
Run from the repository root after `make calib-model` (the objects) and `make -C . build/sim/layout_sim`."""
import os, re, subprocess, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import text_order as to

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..'))
SIM = os.path.join(ROOT, 'build', 'sim', 'layout_sim')
STRETCH_PAGES = 16   # the mover maps the stretch's first 7 pages (level 1) and 9 more (level 2): src/core/sram/sram.c
IFILL, FASTFILL = 110, 23   # measured (EXP-0100): 104 straight on, 115 after a jump; measured_timings.txt: ifastfill=23

def link_cmd():
    out = subprocess.run(['make', '-n', '-W', 'build/arm-qemu/cpu.txt', 'build/calib-model/nds4nspire.elf'], cwd=ROOT,
                         capture_output=True, text=True).stdout
    for l in out.split('\n'):
        if '-o build/calib-model/nds4nspire.elf' in l: return l
    sys.exit('layout_eval: no link command for build/calib-model/nds4nspire.elf (make calib-model first)')

def link(ordering, outdir):
    """The calib-model link with ORDERING (hot_sections.ld's form) in place of src/core/sram/hot_sections.ld."""
    os.makedirs(outdir, exist_ok=True)
    full = os.path.join(outdir, 'hot_sections_arm.ld')
    body = open(ordering).read().rstrip('\n').split('\n')
    assert body[-1].strip() == '}', ordering
    tail = open(os.path.join(ROOT, 'src', 'core', 'sram', 'cold_tail_arm.ld')).read()
    open(full, 'w').write('\n'.join(body[:-1]) + '\n' + tail)
    cmd = link_cmd()
    cmd = cmd.replace('--section-ordering-file=build/gen/hot_sections_arm.ld', '--section-ordering-file=' + full)
    elf, mp = os.path.join(outdir, 'nds4nspire.elf'), os.path.join(outdir, 'link.map')
    cmd = cmd.replace('-o build/calib-model/nds4nspire.elf', '-o %s -Wl,-Map=%s' % (elf, mp))
    r = subprocess.run(cmd, shell=True, cwd=ROOT, capture_output=True, text=True)
    if r.returncode: sys.exit('layout_eval: link failed:\n' + r.stderr[-2000:])
    return elf, mp

def syms(elf):
    d = {}
    for l in subprocess.run(['arm-none-eabi-nm', elf], capture_output=True, text=True).stdout.split('\n'):
        q = l.split()
        if len(q) == 3: d[q[2]] = int(q[0], 16)
    return d

def text_range(elf):
    for l in subprocess.run(['arm-none-eabi-objdump', '-h', elf], capture_output=True, text=True).stdout.split('\n'):
        q = l.split()
        if len(q) > 3 and q[1] == '.text': return int(q[3], 16), int(q[3], 16) + int(q[2], 16)

def reloc(base_map, new_map, path):
    a, b = {}, {}
    for addr, size, sec, obj in to.read_map(base_map): a.setdefault((sec, obj), []).append((addr, size))
    for addr, size, sec, obj in to.read_map(new_map): b.setdefault((sec, obj), []).append((addr, size))
    n = moved = 0
    with open(path, 'w') as f:
        for k, la in a.items():
            lb = b.get(k, [])
            for (x, s), (y, t) in zip(la, lb):
                if s != t: continue
                f.write('%x %x %x\n' % (x, x + s, y)); n += 1; moved += x != y
    return n, moved

def sim(trace, rel, fastlo, fasthi, textlo, texthi):
    out = subprocess.run([SIM, trace, rel, '%x' % fastlo, '%x' % fasthi, '%x' % textlo, '%x' % texthi],
                         capture_output=True, text=True).stdout
    # frame, slow, fast, tlbi, tlbd, tlb cycles, then the plugin's: misses, fast misses, tlbi, tlbd
    fr = [tuple(map(int, re.findall(r'\d+', l))) for l in out.split('\n') if l.startswith('frame ')]
    fr = fr[1:]   # the first traced frame warms the replay's empty cache and TLB
    n = max(len(fr), 1)
    m = lambda k: sum(f[k] for f in fr) / n
    return {'slow': m(1), 'fast': m(2), 'tlbi': m(3), 'tlbd': m(4), 'tlbc': m(5), 'pslow': m(6) - m(7), 'pfast': m(7),
            'ptlbi': m(8), 'ptlbd': m(9), 'frames': n}

def cost(r):
    return r['slow'] * IFILL + r['fast'] * FASTFILL + r['tlbc']

_base = {}
def base(tr, tmp):
    """The replay at the traced layout itself (no relocation), once per trace."""
    if tr not in _base:
        run = os.path.dirname(tr)
        bel = os.path.join(run, 'game_test')
        lo, hi = text_range(bel)
        bs = syms(bel)
        ident = os.path.join(tmp, 'ident.txt')
        open(ident, 'w').close()
        _base[tr] = (lo, hi, sim(tr, ident, bs['nds_hot_begin'], bs['nds_hot_end'], lo, hi))
    return _base[tr]

def label(tr):
    return os.path.basename(os.path.dirname(tr))

def evaluate(base_map, ordering, traces, tmp, verbose):
    os.makedirs(tmp, exist_ok=True)
    elf, mp = link(ordering, tmp)
    rel = os.path.join(tmp, 'reloc.txt')
    n, moved = reloc(base_map, mp, rel)
    s = syms(elf)
    res = []
    for tr in traces:
        lo, hi, b = base(tr, tmp)
        x = sim(tr, rel, s['nds_hot_begin'], min(s['nds_hot_end'], s['nds_hot_begin'] + STRETCH_PAGES * 4096), lo, hi)
        res.append((cost(x) - cost(b)) / 396000)
        if verbose:
            print('%-10s frames %3d  plugin %6.0f/%6.0f tlb %5.0f/%5.0f  replay %6.0f/%6.0f tlb %5.0f/%5.0f  '
                  'new %6.0f/%6.0f tlb %5.0f/%5.0f  %+7.3f ms' % (
                label(tr), b['frames'], b['pslow'], b['pfast'], b['ptlbi'], b['ptlbd'], b['slow'], b['fast'], b['tlbi'],
                b['tlbd'], x['slow'], x['fast'], x['tlbi'], x['tlbd'], res[-1]))
    return res, s['nds_hot_end'] - s['nds_hot_begin'], n, moved

def main(argv):
    if argv and argv[0] == '--map':
        # the base map: the traced ELF's own link (its ordering file) relinked with a map; its .text must be the ELF's
        ordering, elf_dir, out = argv[1], argv[2], argv[3]
        tmp = tempfile.mkdtemp(dir=os.path.join(ROOT, 'build', 'tmp'), prefix='lmap.')
        elf, mp = link(ordering, tmp)
        a = subprocess.run(['arm-none-eabi-objcopy', '-O', 'binary', '-j', '.text', elf, '/dev/stdout'],
                           capture_output=True).stdout
        b = subprocess.run(['arm-none-eabi-objcopy', '-O', 'binary', '-j', '.text', os.path.join(elf_dir, 'game_test')
                            if os.path.exists(os.path.join(elf_dir, 'game_test')) else elf_dir, '/dev/stdout'],
                           capture_output=True).stdout
        if a != b: sys.exit('layout_eval: the relink\'s .text is not the traced ELF\'s (another ordering or objects?)')
        open(out, 'w').write(open(mp).read())
        print('layout_eval: %s' % out)
        return
    keep, verbose = None, '-v' in argv
    if verbose: argv.remove('-v')
    if '--keep' in argv:
        i = argv.index('--keep'); keep = argv[i + 1]; del argv[i:i + 2]
    if '--' not in argv: sys.exit(__doc__)
    i = argv.index('--')
    base_map, orderings, traces = argv[0], argv[1:i], argv[i + 1:]
    tmp = keep or tempfile.mkdtemp(dir=os.path.join(ROOT, 'build', 'tmp'), prefix='leval.')
    print('%-24s %6s ' % ('ordering', 'hot B') + ' '.join('%8s' % label(t)[-8:] for t in traces) + '      sum')
    for o in orderings:
        res, hot, n, moved = evaluate(base_map, o, traces, os.path.join(tmp, os.path.basename(o)), verbose)
        print('%-24s %6d ' % (os.path.basename(o)[:24], hot) + ' '.join('%+8.3f' % r for r in res) + ' %+8.3f' % sum(res),
              flush=True)

if __name__ == '__main__':
    main(sys.argv[1:])
