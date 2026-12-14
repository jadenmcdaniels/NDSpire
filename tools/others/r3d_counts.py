#!/usr/bin/env python3
"""The fast rasteriser's counters of a frame window (dec05, lane `others`), from two PC counting runs of one scene
(tools/others/pc.sh, r3dstats=1) that end at the window's first and last frame: the second run's counters minus the
first's, per frame of the window, and the kernel table (r3df-kernel lines of a counting build) by class.

    python3 tools/others/r3d_counts.py TO_START.err TO_END.err [model=RUN]

model=RUN (a tools/others/run.sh run of the same window): adds the ARM model's instructions and cycles a frame of
the kernels' functions and of the walker, and per visit / per polygon-line.
"""
import collections
import os
import re
import sys

KV = re.compile(r'([A-Za-z_0-9]+)=(\d+)(?:/(\d+))?(?:/(\d+))?(?:/(\d+))?')


def parse(path):
    lines = {}
    kern = collections.OrderedDict()
    for l in open(path):
        if l.startswith('r3df-kernel '):
            p = l.split()
            key = p[1] + ' ' + ' '.join(p[5:])
            kern[key] = [int(p[2]), int(p[3]), int(p[4])]
        elif l.startswith('r3df') or l.startswith('r3d7-spans') or l.startswith('geomskim'):
            tag = l.split()[0]
            if tag in ('r3d7-spans',):
                tag = tag + ':' + ' '.join(l.split()[1:3])
            vals = collections.OrderedDict()
            for m in KV.finditer(l):
                vals[m.group(1)] = [int(x) for x in m.groups()[1:] if x is not None]
            lines.setdefault(tag, vals)
    return lines, kern


def main():
    a = [x for x in sys.argv[1:] if '=' not in x]
    opt = dict(x.split('=', 1) for x in sys.argv[1:] if '=' in x)
    (la, ka), (lb, kb) = parse(a[0]), parse(a[1])
    nf = lb['r3df']['frames'][0] - la['r3df']['frames'][0]
    print('window: %d frames (%s minus %s); per frame:' % (nf, a[1], a[0]))
    for tag, vals in lb.items():
        if tag.startswith('r3d7') or tag == 'r3df-kernels':
            continue
        out = []
        for k, v in vals.items():
            v0 = la.get(tag, {}).get(k, [0] * len(v))
            d = [(x - y) / nf for x, y in zip(v, v0)]
            out.append('%s=%s' % (k, '/'.join('{:,.1f}'.format(x) for x in d)))
        print('  %s %s' % (tag, ' '.join(out)))
    rows = []
    tot = 0.0
    for k, v in kb.items():
        v0 = ka.get(k, [0, 0, 0])
        d = [(x - y) / nf for x, y in zip(v, v0)]
        rows.append((d[1], k, d))
        tot += d[1]
    rows.sort(reverse=True)
    print('kernel classes by pixel visits a frame (two-pass: pass = pixels that passed the depth test, pass 2 runs '
          'on them):')
    print('  %10s %6s %10s %10s  %s' % ('visits', 'share', 'calls', 'pass', 'kernel / flags'))
    for px, k, d in rows:
        if px < 1:
            continue
        print('  %10s %5.1f%% %10s %10s  %s' % ('{:,.0f}'.format(px), 100 * px / tot, '{:,.0f}'.format(d[0]),
                                                '{:,.0f}'.format(d[2]), k))
    print('  %10s' % '{:,.0f}'.format(tot))
    if 'model' in opt:
        sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'speed'))
        import speed_report as sr
        # frames only: the run's heavy / light class directories (split_report.sh) when it has them; the whole run's
        # per-function totals also hold the instructions after the last frame
        dirs = [os.path.join(opt['model'], c) for c in ('heavy', 'light')
                if os.path.exists(os.path.join(opt['model'], c, 'model.out'))] or [opt['model']]
        n = 0
        f, c = collections.Counter(), collections.Counter()
        for d in dirs:
            r = sr.analyze(d)
            n += r['n']
            f.update(r['funcs'])
            c.update(r['fcycles'])
        print('model (%s, %d frames%s): rasteriser functions a frame' % (opt['model'], n,
                                                                         ', heavy + light' if len(dirs) > 1 else ''))
        groups = [
            ('pass 1, W (depth test of W-buffered spans)', r'^r3df_p1_w[048]_arm$'),
            ('pass 1, Z', r'^r3df_p1_z(_eqw)?_arm$'),
            ('pass 2 fused white (8 / 16-bit texels)', r'^r3df_p2_white(8|16)_arm$'),
            ('pass 2a texel fetch', r'^r3df_p2a_'),
            ('pass 2b colour (gour / mod / white / trans)', r'^r3df_p2b_'),
            ('two-pass C wrappers (k2_body: dispatch, edge bits)', r'^r3df_k_(white|mod|gour|trans|transnd)_'),
            ('shadow / mask (asm + C)', r'^r3df_(mask_w[048]_arm|k_shadow|k_mask)'),
            ('single-pass fused (eqw flat)', r'eqw_flatzt_arm$'),
            ('generic kernel and C pass 1/2', r'^r3df_k_generic$|^k2_pass|^r3df_k_flat'),
            ('walker: band walker', r'^r3df_band_poly$'),
            ('walker: side values / runs / slopes', r'^r3df_(side_values|factor_run|lin_run|side_make|side_x|walk_init|udiv|walk_line|draw_span|shared_rows)'),
            ('walker: stepping walker', r'^r3df_w2_'),
            ('kspan set-up per polygon-band', r'^r3df_kspan_poly$'),
            ('frame set-up (classify, textures, sort)', r'^r3df_(frame_setup|tex_get|build_mod_lut|source_hash|hash_tex_range|tex_frame_begin|prep_band)'),
            ('finish: copy, clear, edge, fog, out', r'^r3df_(copy_cov|fill_words|edge_mark|fog|finish_line|out_)'),
            ('frame loop', r'^r3df_frame$'),
        ]
        tot_i = tot_c = 0
        seen = set()
        print('  %-52s %11s %11s %8s' % ('', 'insns', 'cycles', 'ms'))
        for name, rx in groups:
            m = re.compile(rx)
            gi = gc = 0
            for fn in f:
                if fn not in seen and m.search(fn):
                    seen.add(fn)
                    gi += f[fn]
                    gc += c[fn]
            tot_i += gi
            tot_c += gc
            print('  %-52s %11s %11s %8.2f' % (name, '{:,.0f}'.format(gi / n), '{:,.0f}'.format(gc / n),
                                              gc / n / 396000.0))
        sr.use_engine(opt['model'])
        rest_i = sum(v for k, v in f.items() if k not in seen and sr.part(k) == '3draster')
        rest_c = sum(v for k, v in c.items() if k not in seen and sr.part(k) == '3draster')
        print('  %-52s %11s %11s %8.2f' % ('other rasteriser functions', '{:,.0f}'.format(rest_i / n),
                                          '{:,.0f}'.format(rest_c / n), rest_c / n / 396000.0))
        print('  %-52s %11s %11s %8.2f' % ('3draster', '{:,.0f}'.format((tot_i + rest_i) / n),
                                          '{:,.0f}'.format((tot_c + rest_c) / n), (tot_c + rest_c) / n / 396000.0))


if __name__ == '__main__':
    main()
