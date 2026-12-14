#!/usr/bin/env python3
"""M7 sram1: which of the image's functions go into the hot stretch that the SRAM mover remaps (src/core/sram). From
bench runs made with the plugin's pages=1 (tools/speed/sram_pages.py has the details): every function's instruction
misses per frame in each run, ranked by model ms given back per byte summed over the runs (each run weighs the same),
packed into BUDGET bytes in that order.
  python3 tools/speed/sram_hot.py BUDGET RUN... [> list]           the chosen functions, one per line (mangled name,
                                                                    size, then ms given back in each run)
  python3 tools/speed/sram_hot.py --ld BUDGET RUN... > src/core/sram/hot_sections.ld     the linker's ordering file
  python3 tools/speed/sram_hot.py --ld [--sizes ELF] [--keep OLD.ld] BUDGET RUN...   (in this order; --sizes: the
                                                                    functions' sizes from ELF, the calculator's build)
  python3 tools/speed/sram_hot.py --ld --keep OLD.ld BUDGET RUN...   OLD.ld's functions first in its order (M7 level 2:
                                                                    level 1's measured stretch), the ranking after
Functions in assembler files whose code is one section (jit_stubs.S's originals never run; spu_arm.S, r3df_arm.S)
are taken as their object's section, whole. The stubs' originals are left out: only their copies in the JIT arenas
run (the mover takes those pages by address)."""
import bisect, collections, os, re, subprocess, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import speed_report as sr

args = sys.argv[1:]
ld = args and args[0] == '--ld'
if ld: args = args[1:]
# M7 level 2: --keep FILE: an ordering file's functions first, in its order (level 1's measured stretch), the ranking's
# others after them
# --sizes ELF: the functions' sizes from that ELF (the calculator's build, build/tns/nds4nspire.elf: its code is not
# the size of the qemu build's the runs measured), so the stretch is BUDGET bytes where it runs
sizes_elf = None
if args and args[0] == '--sizes':
    sizes_elf = args[1]
    args = args[2:]
keep = []
if args and args[0] == '--keep':
    keep = [m.group(1) for m in re.finditer(r'^  \*\(\.text\.([A-Za-z0-9_.$]+)\)$', open(args[1]).read(), re.M)]
    args = args[2:]
budget = int(args[0], 0)
runs = args[1:]

score = collections.Counter()     # ms per frame given back, summed over the runs
per_run = collections.defaultdict(dict)
size = {}
section = {}
for run in runs:
    rows, _ = sr.read_model(os.path.join(run, 'model.out'))
    frames = len(rows['frames'])
    fill = int(rows['model'][1])
    save = fill - (int(rows['fast'][1]) if 'fast' in rows else fill // 4)
    elf = os.path.join(run, 'game_test')
    text = []
    for l in subprocess.run(['arm-none-eabi-nm', '-S', '-n', elf], capture_output=True, text=True).stdout.split('\n'):
        q = l.split(' ', 3)
        if len(q) == 4 and q[2] in 'tTwW' and re.match('^[0-9a-f]+$', q[1]):
            text.append((int(q[0], 16), int(q[1], 16), q[3]))
    text.sort()
    ta = [t[0] for t in text]
    arenas = []
    for l in open(os.path.join(run, 'run.txt'), errors='replace'):
        m = re.match(r'mem: jit[79]\.(stubs|arena) ([0-9a-f]+) (\d+)', l)
        if m: arenas.append((int(m.group(2), 16), int(m.group(3))))
    miss = collections.Counter()
    for l in open(os.path.join(run, 'model.out.misses')):
        q = l.split()
        if q[0] == 'pc': continue
        pc = int(q[0], 16)
        if any(a <= pc < a + n for a, n in arenas): continue
        i = bisect.bisect_right(ta, pc) - 1
        if i < 0 or pc >= text[i][0] + max(text[i][1], 4): continue
        miss[text[i][2]] += int(q[1])
    for (a, sz, n) in text:
        if n in miss:
            size[n] = sz
    for n, m in miss.items():
        v = m * save / frames / (sr.MHZ * 1000)
        score[n] += v
        per_run[n][run] = v

present = None
# perf/layout: functions the cold tail places (the fixed cold block and what follows it: .r3dsmall's small-polygon
# path, which no *(.text.NAME) line can take) are no candidates: in the runs' link and in the sizes ELF
def placed_by_tail(elf):
    out, cb = set(), None
    nm = subprocess.run(['arm-none-eabi-nm', elf], capture_output=True, text=True).stdout.split('\n')
    for l in nm:
        q = l.split()
        if len(q) == 3 and q[2] == 'nds_cold_begin': cb = int(q[0], 16)
    if cb is not None:
        for l in nm:
            q = l.split()
            if len(q) == 3 and q[1] in 'tTwW' and int(q[0], 16) >= cb: out.add(q[2])
    return out
tail_placed = placed_by_tail(os.path.join(runs[0], 'game_test'))
if sizes_elf:
    tail_placed |= placed_by_tail(sizes_elf)
    present = set()
    for l in subprocess.run(['arm-none-eabi-nm', '-S', sizes_elf], capture_output=True, text=True).stdout.split('\n'):
        q = l.split(' ', 3)
        if len(q) == 4 and q[2] in 'tTwW' and re.match('^[0-9a-f]+$', q[1]):
            present.add(q[3])
            if q[3] in size: size[q[3]] = int(q[1], 16)
# assembler objects: their functions share one section; jit_stubs.S never (copies run). (perf/layout: spu_arm.S has one
# section per function now, .text.spu_batch_arm: named like a C function)
ASM = {}
SECT_OF = [(re.compile(r'jit_tk_'), '*(.text.jit_io_hot)'),   # interp_glue.cpp JTK: one section for all of them
           (re.compile(r'^_ZL\d+jit_io7_(?!family|thunk)'), '*(.text.jit_io7)')]   # integ/spu: JTK7, the ARM7's (whole)
# the stubs' originals never run (their copies do); library and assembler functions whose input section is not
# .text.NAME cannot be placed by name (newlib's, libgcc's, src/platform's shims, the .S kernels)
# M7 level 2: and the bench runner's own (timing_frame_mark: not in the calculator's program); integ/spu: spu_arm.S's
# labels (spu_arm_adpcm, spu_arm_pcm: in its one .text section)
skip0 = re.compile(r'^(stub|stubs_|jit_stubs|mem(cpy|set|move|cmp)$|__|_?_?aeabi|str[a-z]*$|g2d_run8basef_arm$|spu_arm_'
                   r'|timing_frame_mark$)')
# perf/layout: a library function that has its own section .text.NAME in the archives both ARM links take (newlib's
# memcpy, memset, memmove; libgcc's __udivmoddi4: built with -ffunction-sections) can be named like ours; the ones in a
# plain .text (libgcc's assembler __udivsi3 / __aeabi_*) still cannot
def lib_sections():
    names = set()
    for lib in ('libc.a', 'libgcc.a'):
        path = subprocess.run(['arm-none-eabi-gcc', '-marm', '-march=armv5te', '-print-file-name=' + lib],
                              capture_output=True, text=True).stdout.strip()
        if not os.path.exists(path): continue
        for l in subprocess.run(['arm-none-eabi-objdump', '-h', path], capture_output=True, text=True).stdout.split('\n'):
            q = l.split()
            if len(q) > 2 and q[1].startswith('.text.'): names.add(q[1][6:])
    return names
LIBSECT = lib_sections()
class _Skip:
    def match(self, n): return bool(skip0.match(n)) and n not in LIBSECT
skip = _Skip()
cands = [n for n in score if size.get(n, 0) > 0 and not skip.match(n) and (present is None or n in present)
         and n not in tail_placed]
# M7: a section that holds many functions (SECT_OF: jit_io_hot, every jit_tk_* of interp_glue.cpp) goes in whole, so it
# is one unit: all its functions' ms over all its bytes (with --sizes: every function of it in that ELF), placed
# where its best function would go; its first member stands for it in chosen[] (the others follow it)
group_size, group_members = {}, {}
for r, st in SECT_OF:
    members = [c for c in cands if r.search(c)]
    if not members: continue
    total = sum(size[c] for c in members)
    if sizes_elf:
        total = 0
        for l in subprocess.run(['arm-none-eabi-nm', '-S', sizes_elf], capture_output=True, text=True).stdout.split('\n'):
            q = l.split(' ', 3)
            if len(q) == 4 and q[2] in 'tTwW' and re.match('^[0-9a-f]+$', q[1]) and r.search(q[3]): total += int(q[1], 16)
    lead = max(members, key=lambda c: score[c] / size[c])
    group_size[lead] = total
    group_members[lead] = members
    score_lead = sum(score[c] for c in members)
    for c in members:
        if c != lead: cands.remove(c)
    score[lead + ' (group)'] = score_lead
# review-sram1 N5: a compiler clone (.part.N, .isra.N, .constprop.N) of a chosen function goes in with it (GCC may move
# the hot body into one after a merge; tns_link checks that every clone of a listed function is inside the stretch);
# its bytes count, a .cold part stays out
CLONE = re.compile(r'\.(part|isra|constprop)\.\d+$')
def clone_base(n):
    while CLONE.search(n): n = n[:CLONE.search(n).start()]
    return n
all_text = {}
for l in subprocess.run(['arm-none-eabi-nm', '-S', sizes_elf or os.path.join(runs[0], 'game_test')], capture_output=True,
                        text=True).stdout.split('\n'):
    q = l.split(' ', 3)
    if len(q) == 4 and q[2] in 'tTwW' and re.match('^[0-9a-f]+$', q[1]): all_text[q[3]] = int(q[1], 16)
clones = collections.defaultdict(list)
for n in all_text:
    if '.cold' not in n and not skip.match(n): clones[clone_base(n)].append(n)
def clone_extra(n, taken):
    return [c for c in clones.get(clone_base(n), []) if c != n and CLONE.search(c) and c not in taken and c not in group_size]
def unit_size(n): return group_size.get(n, size[n])
def unit_score(n): return score[n + ' (group)'] if n in group_size else score[n]
cands.sort(key=lambda n: -unit_score(n) / unit_size(n))
chosen, used = [], 0
for n in keep:   # (jit_io_hot: the section of the jit_tk_* functions, SECT_OF: they go where it was)
    group = [c for c in group_size] if n == 'jit_io_hot' else [n]
    for g in group:
        sz = unit_size(g) if g in group_size else size.get(g, 0)
        if not sz or skip.match(g) or g in chosen: continue
        chosen.append(g); used += (sz + 7) & ~7
        for c in ([] if g in group_size else clone_extra(g, set(chosen))):
            size.setdefault(c, all_text[c]); chosen.append(c); used += (all_text[c] + 7) & ~7
kept = set(chosen)
for n in cands:
    if n in kept: continue
    extra = [] if n in group_size else clone_extra(n, kept)
    s = ((unit_size(n) + 7) & ~7) + sum((all_text[c] + 7) & ~7 for c in extra)   # (functions are 4- or 8-byte aligned)
    if used + s > budget: continue
    chosen.append(n); used += s; kept.add(n)
    for c in extra:
        size.setdefault(c, all_text[c]); chosen.append(c); kept.add(c)
if ld:
    print('/* M7: the hot stretch the SRAM mover remaps (src/core/sram/sram.c, DEVNOTES "M7 on-chip SRAM").')
    print('   Generated by tools/speed/sram_hot.py --ld %d from the runs %s;' % (budget, ' '.join(os.path.relpath(r) for r in runs)))
    print('   %d functions, %d bytes, ranked by model ms given back per byte%s. Passed to the link as' % (
        len(chosen), used, ' (after the %d of the --keep file, in its order)' % len(keep) if keep else ''))
    print('   --section-ordering-file (ld 2.43 or later): these statements come first in .text. */')
    print('.text : {')
    print('  *crt0.o(.text)')
    print('  . = ALIGN(0x1000);')
    print('  KEEP(*(.text.nds_hot_begin))')
    done = set()
    for n in chosen:
        st = ASM.get(n) or next((v for r, v in SECT_OF if r.search(n)), None) or '*(.text.%s)' % n
        if st not in done: print('  %s' % st)
        done.add(st)
    print('  KEEP(*(.text.nds_hot_end))')
    print('}')
else:
    tot = sum(unit_score(n) for n in chosen)
    print('# %d functions, %d bytes of %d, %.2f ms a frame summed over %d runs' % (len(chosen), used, budget, tot, len(runs)))
    for n in chosen:
        ms = [sum(per_run[c].get(r, 0) for c in group_members.get(n, [n])) for r in runs]
        print('%s %d %s' % (n, unit_size(n), ' '.join('%.3f' % v for v in ms)))
