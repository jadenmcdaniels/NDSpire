#!/usr/bin/env python3
"""Stage-0 sizing of lane klines: runs of in-a-row (token) replays of the halted ARM9, from the KLPROBE log
(NDS_KLPROBE=FILE on the PC headless build with tools/cpu/klines_probe.patch applied). One line per dispatched event:
    task time vcount quick h9 h7 out fail
out (memo_irq's outcome, ARM9_INTERRUPT only): 0 not called (ARM9 running), 1 token (in a row), 2 full replay,
3 recording begun, 4 not taken, 5 ARM7 awake, 6 state, 7 no record / window, 8 backoff, 9 inside a recording, 10 limit.
usage: klines_runs.py LOG MODEL_OUT FIRSTFRAME MEASURE   (MODEL_OUT: the same window's model.out, for its frame count)
"""
import collections
import sys

UPDATE_RUN, CART9, S256, S355, GX, IRQ9, IRQ7, SPU = 0, 2, 12, 13, 16, 17, 18, 19
NAMES = {0: 'update_run', 1: 'reset_cycles', 2: 'cart9_word', 3: 'cart7_word', 4: 'dma9_0', 5: 'dma9_1', 6: 'dma9_2',
         7: 'dma9_3', 8: 'dma7_0', 9: 'dma7_1', 10: 'dma7_2', 11: 'dma7_3', 16: 'gpu3d_cmds', 17: 'irq9', 18: 'irq7',
         19: 'spu', 21: 'timer9_0', 22: 'timer9_1', 23: 'timer9_2', 24: 'timer9_3', 25: 'timer7_0', 26: 'timer7_1',
         27: 'timer7_2', 28: 'timer7_3'}


def main():
    log, model, first, measure = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4])
    ins = None
    for ln in open(model):
        if ln.startswith('frame_insns '):
            ins = [int(x) for x in ln.split()[1:]]
            break
    # events per frame: a frame ends with the S355 event that enters line 192 (endFrame)
    frames = [[]]
    for ln in open(log):
        f = ln.split()
        e = (int(f[0]), int(f[1]), int(f[2]), int(f[3]), int(f[4]), int(f[5]), int(f[6]), int(f[7], 16))
        frames[-1].append(e)
        if e[0] == S355 and e[2] == 191:
            frames.append([])
    if not frames[-1]:
        frames.pop()
    nfr = len(frames)
    # class per frame from the model's per-frame host instructions (frames from MEASURE on)
    cls = {}
    # the class of a frame by what the guest did: an idle frame (the game's logic every second frame does not run)
    # has 179-211 token lines, a drawing frame 0-112 (fast timing, aa0c975); the model's frame_insns overlap
    # (idle 0.74M-3.41M, drawing 3.14M-18M host instructions), so no fsplit separates them exactly
    for j in range(len(ins)):
        fi = measure - first + j
        if fi < len(frames):
            ntok = sum(1 for e in frames[fi] if e[0] == IRQ9 and e[6] == 1)
            cls[fi] = 'light' if ntok >= 120 else 'heavy'
    out = {}
    for cut_spu in (False, True):
        st = {c: collections.Counter() for c in ('light', 'heavy')}
        hist = {c: collections.Counter() for c in ('light', 'heavy')}
        enders = {c: collections.Counter() for c in ('light', 'heavy')}
        nfc = collections.Counter()
        for fi, evs in enumerate(frames):
            c = cls.get(fi)
            if c is None:
                continue
            nfc[c] += 1
            run = 0
            between = []   # non-plain events since the last token application
            for e in evs:
                t, tm, v, q, h9, h7, o, fail = e
                if t == IRQ9 and o == 1:
                    if cut_spu and any(x[0] == SPU for x in between) and run:
                        hist[c][run] += 1
                        enders[c]['spu'] += 1
                        run = 0
                    run += 1
                    st[c]['tok'] += 1
                    between = []
                    continue
                plain = (t in (S256, S355) and q == 1) or (t == SPU and not cut_spu)
                if not plain:
                    between.append(e)
                if t == IRQ9 and o != 1 and o != 0:
                    st[c]['irq_from_halt_other'] += 1
                if run and t == IRQ9 and o != 1:
                    # the run ended here: name the first non-plain event since the last token; none: the token's own
                    # test failed at this interrupt (fail 0x200 = an event inside the record's time: name it)
                    first = between[0] if between else e
                    nm = ender(first, e)
                    if first is e and (fail & 0x200):
                        # the first event within 2,000 cycles that the window refuses (not the executed response's
                        # own wake of the ARM9, not a quiet line end, not the SPU's event)
                        nm = 'inside the response: ?'
                        for nx in evs[evs.index(e) + 1:]:
                            if nx[1] - tm > 2000:
                                break
                            if (nx[0] == UPDATE_RUN and nx[4] == 0) or nx[0] in (S256, SPU) or (nx[0] == S355 and nx[3] == 1):
                                continue
                            nm = 'inside the response: ' + (ender(nx, None) if nx[0] in (S256, S355) else NAMES.get(nx[0], str(nx[0])))
                            break
                    enders[c][nm] += 1
                    hist[c][run] += 1
                    run = 0
                elif run and not plain and (t in (S256, S355) and q == 0) and v in (191, 261, 262):
                    # a frame-end line ends it (the token is dropped at the frontend's next run anyway)
                    enders[c][ender(e, e)] += 1
                    hist[c][run] += 1
                    run = 0
                    between = []
            if run:
                enders[c]['frame_end'] += 1
                hist[c][run] += 1
        out[cut_spu] = (st, hist, enders, nfc)
    for cut_spu in (False, True):
        st, hist, enders, nfc = out[cut_spu]
        print('== runs %s' % ('cut at every SPU event' if cut_spu else 'as the token sees them (SPU events inside)'))
        for c in ('light', 'heavy'):
            n = nfc[c]
            if not n:
                continue
            tot = sum(hist[c].values())
            lines = sum(k * v for k, v in hist[c].items())
            print('%s: %d frames, token lines %.1f a frame, runs %.1f a frame, mean run %.2f, lines in runs >= 2 %.1f, '
                  'lines a perfect batch removes (sum of R-1) %.1f a frame' %
                  (c, n, st[c]['tok'] / n, tot / n, lines / max(tot, 1),
                   sum(k * v for k, v in hist[c].items() if k >= 2) / n,
                   sum((k - 1) * v for k, v in hist[c].items()) / n))
            bins = [(1, 1), (2, 3), (4, 7), (8, 15), (16, 31), (32, 63), (64, 127), (128, 263)]
            row = []
            for lo, hi in bins:
                r = sum(v for k, v in hist[c].items() if lo <= k <= hi)
                l = sum(k * v for k, v in hist[c].items() if lo <= k <= hi)
                row.append('%d-%d: %.2f runs %.1f lines' % (lo, hi, r / n, l / n))
            print('  hist (a frame): ' + '; '.join(row))
            print('  enders (a frame): ' + ', '.join('%s %.2f' % (k, v / n) for k, v in enders[c].most_common()))
    print('frames in log %d' % nfr)


def ender(e, at):
    t, tm, v, q, h9, h7, o, fail = e
    if t == S355 and q == 0:
        return 'line %d end (full path: %s)' % (v, {191: 'V-blank', 261: 'last line', 262: 'frame'}.get(v, 'other'))
    if t == S256 and q == 0:
        return 'H-blank full path (%s)' % ('line 0' if v == 0 else 'line 215' if v == 215 else 'drawn/other')
    if t == IRQ9:
        a = at
        if e is at:
            # no other event: the token's own tests failed
            return 'irq9 not token: out %d fail %x' % (a[6], a[7])
        return 'irq9 (ARM9 %s)' % ('halted' if h9 else 'running')
    if t == UPDATE_RUN:
        return 'update_run (%s)' % ('ARM7 woke' if not h7 else 'ARM9 woke' if not h9 else 'halt')
    return NAMES.get(t, 'task %d' % t)


main()
