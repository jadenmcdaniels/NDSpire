#!/usr/bin/env python3
"""rom_model.py (fe/polish1): what a game's ROM reads cost on the calculator for a ROM cache size, from a trace of its
reads and the .ndz's page table.

  build/pc/nds4nspire ... --game G.ndz.tns --rom-trace T.txt     (the PC program: "frame offset length" per read)
  tools/rom_model.py G.ndz T.txt [--kb 1024,2048,3072,4096] [--ahead 0,2,4] [--policy lru,slru] [--frames A-B]

The cache is romsrc's: 32 KB pages, LRU (src/rom/rom_cache.c); a miss reads the page's compressed bytes and inflates
them. The cost model is fitted to a calculator log (build/calc/run3, frames 0-229, where the PC run's misses
match the calculator's one for one): CALL ms per file read, SEEK ms more when the read does not start where the last
one ended, INFL ms to inflate a page (FINDINGS Part 31). --ahead W: romsrc's read-ahead (src/app/romsrc.c
fill_ahead): a miss on the page after the last missed one reads up to W pages in one call into the read-ahead buffer
(their file bytes; each inflated when the game reaches it); romsrc's W is 2 (RA_PAGES, a 64 KB buffer). --policy slru: a two-part LRU (half the slots protected, a page moves
there when read again after 4 other misses), the "smarter policy" tried and not kept."""
import struct, sys, collections, argparse

CALL, SEEK, INFL = 6.6, 84.6, 6.0

def table(path):
    with open(path, 'rb') as f:
        h = f.read(0x40)
        pages = struct.unpack_from('<I', h, 16)[0]
        f.seek(0xA80)
        t = struct.unpack('<%dI' % (pages + 1), f.read(4 * (pages + 1)))
    return [t[i + 1] - t[i] for i in range(pages)]

def trace(path):
    lines = open(path).read().splitlines()
    out, playing = [], 0 if any(l.startswith('# playing') for l in lines) else 1   # (a trace without the marker: all)
    for l in lines:
        if l.startswith('# playing'):
            playing = int(l.split()[2])
            continue
        fr, off, ln = map(int, l.split())
        out.append((fr, off, ln, playing))
    return out

def run(sizes, tr, slots, ahead=0, policy='lru', bufkb=64, frames=None):
    od, prot = collections.OrderedDict(), collections.OrderedDict()
    born, nmiss_all = {}, 0
    last_end, prev_miss, win = -2, -5, 1
    buf = set()
    r = dict(misses=0, calls=0, seeks=0, kb=0.0, ms=0.0, ahead_hits=0)
    P = slots // 2
    def hit(p):
        if policy == 'lru':
            if p in od: od.move_to_end(p); return True
            return False
        if p in prot: prot.move_to_end(p); return True
        if p in od:
            if nmiss_all - born[p] >= 4:
                del od[p]; prot[p] = 1
                if len(prot) > P:
                    q, _ = prot.popitem(last=False); od[q] = 1; born[q] = nmiss_all
            else: od.move_to_end(p)
            return True
        return False
    def insert(p):
        if len(od) + len(prot) >= slots:
            if od: od.popitem(last=False)
            else: prot.popitem(last=False)
        od[p] = 1; born[p] = nmiss_all
    for fr, off, ln, playing in tr:
        count = playing and (frames is None or frames[0] <= fr <= frames[1])
        for p in range(off >> 15, ((off + ln - 1) >> 15) + 1):
            if p >= len(sizes) or hit(p): continue
            nmiss_all += 1
            if count: r['misses'] += 1
            if p in buf:
                buf.discard(p)
                if count: r['ahead_hits'] += 1; r['ms'] += INFL
            else:
                k = 1
                if ahead and prev_miss == p - 1: win = min(win * 2, ahead); k = win
                else: win = 1
                run_, tot = [p], sizes[p]
                for q in range(p + 1, min(p + k, len(sizes))):
                    if q in od or q in prot or tot + sizes[q] > bufkb * 1024: break
                    run_.append(q); tot += sizes[q]
                seek = last_end != p
                if count:
                    r['calls'] += 1; r['seeks'] += seek; r['kb'] += tot / 1024
                    r['ms'] += CALL + SEEK * seek + INFL
                last_end = run_[-1] + 1
                buf = set(run_[1:])
            prev_miss = p
            insert(p)
    r['ms'] = round(r['ms']); r['kb'] = round(r['kb'])
    return r

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('ndz'); ap.add_argument('trace')
    ap.add_argument('--kb', default='1024,2048,3072,4096')
    ap.add_argument('--ahead', default='0')
    ap.add_argument('--policy', default='lru')
    ap.add_argument('--frames')
    a = ap.parse_args()
    sizes, tr = table(a.ndz), trace(a.trace)
    fr = tuple(map(int, a.frames.split('-'))) if a.frames else None
    print('cache KB | policy | ahead | misses | file calls | seeks | KB read | read-ahead hits | model ms (romf + ndz)')
    for kb in map(int, a.kb.split(',')):
        for pol in a.policy.split(','):
            for w in map(int, a.ahead.split(',')):
                r = run(sizes, tr, kb // 32, w, pol, frames=fr)
                print('%d | %s | %d | %d | %d | %d | %d | %d | %d' % (kb, pol, w, r['misses'], r['calls'], r['seeks'], r['kb'],
                                                                   r['ahead_hits'], r['ms']))

if __name__ == '__main__':
    main()
