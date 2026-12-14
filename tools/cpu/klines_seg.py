#!/usr/bin/env python3
"""Stage-0 sizing of lane klines: the model's cost of one in-a-row (token) line, from a run of the KLMARK model ELF
(tools/cpu/klines_probe.patch, built with EV_DEFS=-DNDS_PRESENT_MODEL_KLMARK: timing_frame_mark once after every token application, twice after every full replay).
A segment is the work between two marks; it ends in a token application unless the next segment is the empty one
of a double mark. A segment that ends in a token application holds exactly one idle line's events (the line end, the
H-blank, the interrupt and the token's own test), nothing else: the token holds only when no other event ran.
usage: klines_seg.py RUNDIR"""
import statistics
import sys

run = sys.argv[1]
cyc = ins = None
for ln in open(run + '/model.out'):
    if ln.startswith('frames '):
        cyc = [int(x) for x in ln.split()[1:]]
    elif ln.startswith('frame_insns '):
        ins = [int(x) for x in ln.split()[1:]]
n = len(ins)
TINY = 40
k_c, k_i, o_c, o_i, tiny = [], [], [], [], 0
first, later, prev = [], [], None   # token lines: the first of a run (after other work) and the rest
for j in range(n):
    if ins[j] <= TINY:
        tiny += 1
        continue
    nxt_tiny = j + 1 < n and ins[j + 1] <= TINY
    if nxt_tiny:
        o_c.append(cyc[j]); o_i.append(ins[j])
    elif ins[j] > 2000:
        # a token-ending segment holds one line (about 900 host instructions); larger ones end at the frontend's own
        # frame mark (one a frame), not at an application
        o_c.append(cyc[j]); o_i.append(ins[j]); big_k = globals().setdefault('big_k', []); big_k.append(ins[j])
    else:
        k_c.append(cyc[j]); k_i.append(ins[j])
        (later if prev == 'k' else first).append((cyc[j], ins[j]))
        prev = 'k'
        continue
    prev = 'o'
print('segments %d: token-ending %d, other %d, flags %d' % (n, len(k_c), len(o_c), tiny))
print('token-ending segment: cycles mean %.0f median %.0f p10 %.0f p90 %.0f; instructions mean %.1f median %.0f'
      % (statistics.mean(k_c), statistics.median(k_c), sorted(k_c)[len(k_c) // 10], sorted(k_c)[len(k_c) * 9 // 10],
         statistics.mean(k_i), statistics.median(k_i)))
big = sorted(k_i)[-5:]
print('largest token-ending segments (instructions):', big)
print('token-ending segments 1500..2000 instructions: %d; not followed by a flag but > 2000 (frame marks): %d'
      % (sum(1 for x in k_i if x > 1500), len(globals().get('big_k', []))))
for nm, l in (('first token line of a run', first), ('later token lines', later)):
    c = [x[0] for x in l]
    i = [x[1] for x in l]
    print('%s: %d, cycles mean %.0f median %.0f, instructions mean %.0f, CPI %.2f'
          % (nm, len(l), statistics.mean(c), statistics.median(c), statistics.mean(i), sum(c) / sum(i)))
