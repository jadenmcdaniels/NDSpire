#!/usr/bin/env python3
"""tools/geom/geomprobe.py TRACE [first=N] [verbose=1]: dec05-geom step 1, the ceiling of "geometry that provably never
reaches the screen". Reads a trace written by tools/geom/geomprobe (the engine's executed commands, the clip matrix of
every vertex, every polygon's outcome, the swaps) and prints, per swap (a frame's worth of geometry):
  - what is submitted (FIFO entries, vertices, polygons by primitive type) and what happens to the polygons;
  - why the rejected ones are rejected: every vertex provably outside one clip plane (the per-vertex linear test T
    below, the one a skim can use), culled by winding only, clipped to nothing otherwise;
  - the share of vertices and FIFO entries in units a conservative test rejects whole, per unit: a window of K
    consecutive separate polygons inside a BEGIN_VTXS group (K = 1 2 4 8 16 32, the unit's object-space bounding box
    against the six planes), a whole group, and the online run (no table: after an executed polygon that was rejected
    beyond plane P the following vertices are tested against P alone, one linear form each);
  - whether units repeat from frame to frame (hash of their words) and how many distinct ones there are.

The test (checked against the engine's code in DEVNOTES "Geometry that never reaches the screen"): with the clip matrix
m (row-major, 20.12) the engine computes c_j = floor(S_j / 4096) + m[12 + j], S_j = x m[j] + y m[4 + j] + z m[8 + j],
j = 0..3 for x y z w (geomXformVertex). A vertex is beyond plane P for the engine (clipOutcode's rej) when
  P0: cx + cw < 0;    P1: cw - cx < -12;  P2: cy + cw < -12;  P3: cw - cy < -12;  P4: cz + cw < -12;  P5: cw - cz < -12
(P1..P5 also need all four |c| < 0x3FFFFFFF). Sufficient, with one exact linear form T(x, y, z) per plane:
  sum planes (P0 P2 P4):  T = S_a + S_w + 4096 (m[12 + a] + m[15]);   c_a + c_w <= floor(T / 4096)
  difference planes:      T = S_w - S_a + 4096 (m[15] - m[12 + a]);   c_w - c_a <= floor(T / 4096) + 1
so P0 holds when T < 0, P2/P4 when T < -12 * 4096, P1/P3/P5 when T < -13 * 4096. Over a box the largest T is at a
corner chosen per coefficient sign."""
import sys, struct, array, collections

LIM = (0, -13 * 4096, -12 * 4096, -13 * 4096, -12 * 4096, -13 * 4096)  # T < LIM[P]


def plane_forms(m):
    """the six linear forms (A, B, C, D): T = A x + B y + C z + D"""
    f = []
    for a in range(3):
        f.append((m[a] + m[3], m[4 + a] + m[7], m[8 + a] + m[11], 4096 * (m[12 + a] + m[15])))  # sum
        f.append((m[3] - m[a], m[7] - m[4 + a], m[11] - m[8 + a], 4096 * (m[15] - m[12 + a])))  # difference
    return f


def tame(m):
    """the engine's condition (Gpu3D::skimEnter): no entry of the clip matrix over 2^24 in size, so every clip
    coordinate of every int16 vertex stays under 25 * 2^24 + 2 < 2^29 (no 32-bit wrap in the transform or the tests,
    and clipOutcode's size condition holds)"""
    return all(-0x1000000 <= v < 0x1000000 for v in m)


def vmask(forms, x, y, z):
    """bit P set: the vertex is provably beyond plane P"""
    r = 0
    for p in range(6):
        A, B, C, D = forms[p]
        if A * x + B * y + C * z + D < LIM[p]:
            r |= 1 << p
    return r


def boxmask(forms, lo, hi):
    r = 0
    for p in range(6):
        A, B, C, D = forms[p]
        t = D + max(A * lo[0], A * hi[0]) + max(B * lo[1], B * hi[1]) + max(C * lo[2], C * hi[2])
        if t < LIM[p]:
            r |= 1 << p
    return r


def s16(v):
    v &= 0xFFFF
    return v - 0x10000 if v & 0x8000 else v


def wrap32(v):
    v &= 0xFFFFFFFF
    return v - (1 << 32) if v & 0x80000000 else v


def xform(m, x, y, z):
    return tuple(wrap32(((x * m[j] + y * m[4 + j] + z * m[8 + j]) >> 12) + m[12 + j]) for j in range(4))


def engine_rej(c):
    """clipOutcode's rej bits on transformed coordinates"""
    vx, vy, vz, vw = c
    r = 1 if vx < -vw else 0
    if max(abs(vx), abs(vy), abs(vz), abs(vw)) < 0x3FFFFFFF:
        if -vx + vw < -12: r |= 2
        if vy + vw < -12: r |= 4
        if -vy + vw < -12: r |= 8
        if vz + vw < -12: r |= 16
        if -vz + vw < -12: r |= 32
    return r


VTX = (0x23, 0x24, 0x25, 0x26, 0x27, 0x28)
ATTR = (0x20, 0x21, 0x22)          # COLOR NORMAL TEXCOORD: allowed inside a unit
KS = (1, 2, 4, 8, 16, 32)


def main():
    path = sys.argv[1]
    opt = dict(a.split('=') for a in sys.argv[2:])
    first = int(opt.get('first', 1))
    a = array.array('I')
    with open(path, 'rb') as f:
        a.frombytes(f.read())
    n = len(a) - len(a) % 3

    # ---- pass 1: events into swaps; per vertex command its object coordinates and its clip matrix ----
    sv = [0, 0, 0]
    clip = None
    clipId = -1
    clips = []        # (matrix, forms, tame)
    frames = []
    cur = []
    i = 0
    eidx = 0          # FIFO entries executed since the trace's start
    fifo0 = 0
    stretches = []    # (entries pushed at its end, words)
    ECNT = {0x23: 2, 0x16: 16, 0x17: 12, 0x18: 16, 0x19: 12, 0x1A: 9, 0x1B: 3, 0x1C: 3, 0x34: 32, 0x70: 3, 0x71: 2}
    while i < n:
        k = a[i]
        if k == 0x206:
            stretches.append((a[i + 1], a[i + 2]))
            i += 3
            continue
        if k == 0x207:
            fifo0 = a[i + 1]
            i += 3
            continue
        if k < 0x100: eidx += ECNT.get(k, 1)
        if k == 0x203:
            m = struct.unpack('16i', a[i + 3:i + 19].tobytes())
            clips.append((m, plane_forms(m), tame(m)))
            clipId = len(clips) - 1
            # belongs to the vertex command just before it
            if cur and cur[-1][0] in VTX:
                e = cur[-1]
                cur[-1] = (e[0], e[1], e[2], e[3], clipId, True, e[6])
            i += 21
            continue
        p0, p1 = a[i + 1], a[i + 2]
        i += 3
        if k == 0x202:
            frames.append(cur)
            cur = []
            continue
        if k in VTX:
            if k == 0x23: sv = [s16(p0), s16(p0 >> 16), s16(p1)]
            elif k == 0x24: sv = [s16((p0 & 0x3FF) << 6), s16((p0 & 0xFFC00) >> 4), s16((p0 & 0x3FF00000) >> 14)]
            elif k == 0x25: sv = [s16(p0), s16(p0 >> 16), sv[2]]
            elif k == 0x26: sv = [s16(p0), sv[1], s16(p0 >> 16)]
            elif k == 0x27: sv = [sv[0], s16(p0), s16(p0 >> 16)]
            else:
                def d(v):
                    v = s16(v)
                    q = abs(v) // 8
                    q = -q if v < 0 else q       # C division truncates
                    return q >> 3
                sv = [sv[0] + d((p0 & 0x3FF) << 6), sv[1] + d((p0 & 0xFFC00) >> 4), sv[2] + d((p0 & 0x3FF00000) >> 14)]
            cur.append((k, p0, p1, tuple(sv), clipId, False, eidx))
        elif k == 0x71:
            sv = [s16(p0), s16(p0 >> 16), s16(p1)]
            cur.append((k, p0, p1))
        else:
            cur.append((k, p0, p1))
    nf = len(frames)
    print('%s: %d swaps in the trace, analysed from swap %d' % (path, nf, first))

    # ---- pass 2 ----
    T = collections.Counter()           # totals over the analysed swaps
    outc = collections.Counter()        # polygon outcomes by (type, code)
    why = collections.Counter()
    planeOf = collections.Counter()
    winV = {K: 0 for K in KS}           # vertices in rejected windows of K polygons (box test)
    winE = {K: 0 for K in KS}           # FIFO entries of those units
    winN = {K: [0, 0] for K in KS}      # units, rejected units
    grpV = grpE = 0
    grpN = [0, 0]
    seen = {K: set() for K in KS}
    seenG = set()
    rep = {K: [0, 0, 0] for K in KS}    # rejected units: total, hash seen in the previous swap, hash seen ever
    repG = [0, 0, 0]
    prevH = {K: set() for K in KS}
    prevG = set()
    online = collections.Counter()
    mism = 0
    untame = 0
    grpSizes = collections.Counter()
    runLens = collections.Counter()
    nswaps = 0
    vstate = {}       # executed-entry index of a vertex command -> 1 skimmed (online, 'switch'); absent: executed
    allv = []         # every analysed vertex's entry index
    frameEnd = []     # entries executed at each analysed swap's end
    for fi in range(first, nf):
        fr = frames[fi]
        nswaps += 1
        allv.extend(e[6] for e in fr if e[0] in VTX)
        curH = {K: set() for K in KS}
        curG = set()
        # split into groups: from a BEGIN_VTXS to the event before the next one
        gi = [j for j, e in enumerate(fr) if e[0] == 0x40] + [len(fr)]
        T['entries'] += sum((2 if e[0] == 0x23 else {0x16: 16, 0x17: 12, 0x18: 16, 0x19: 12, 0x1A: 9, 0x1B: 3, 0x1C: 3,
                                                     0x34: 32, 0x70: 3, 0x71: 2}.get(e[0], 1)) for e in fr if e[0] < 0x100)
        T['cmds'] += sum(1 for e in fr if e[0] < 0x100)
        for g in range(len(gi) - 1):
            ev = fr[gi[g]:gi[g + 1]]
            typ = ev[0][1] & 3
            size = 3 + (typ & 1)
            T['groups%d' % typ] += 1
            # the group's vertices in order, each with the FIFO entries since the vertex before (its attributes);
            # the polygons: (outcome, index of its last vertex)
            verts = []   # (xyz, clipId, entries, words tuple, other: a command besides the attributes came before it)
            polys = []
            ent = 0
            words = []
            other = False
            clipChanged = False
            for e in ev[1:]:
                k = e[0]
                if k in VTX:
                    ent += 2 if k == 0x23 else 1
                    words.append((k, e[1], e[2]))
                    if e[5] and verts: clipChanged = True
                    verts.append((e[3], e[4], ent, tuple(words), other, e[6]))
                    ent = 0
                    words = []
                    other = False
                elif k == 0x200:
                    polys.append((e[1], len(verts) - 1))
                elif k == 0x201:
                    T['vtxfull'] += 1
                elif k in ATTR:
                    ent += 1
                    words.append((k, e[1], 0))
                elif k < 0x100 and k != 0x41:
                    other = True  # (after the last vertex: the next group's set-up; harmless there)
            nv = len(verts)
            T['verts'] += nv
            T['verts%d' % typ] += nv
            T['polys'] += len(polys)
            if clipChanged: T['clipchg_groups'] += 1
            if any(v[4] for v in verts[1:]): T['othercmd_groups'] += 1
            grpSizes[min(nv, 4096).bit_length()] += nv
            if nv == 0:
                continue
            # per vertex: the provable planes
            vm = []
            for (xyz, cid, _e, _w, _o, _i) in verts:
                m, forms, tm = clips[cid]
                if not tm:
                    untame += 1
                    vm.append(0)
                else:
                    vm.append(vmask(forms, *xyz))
            # per polygon: its vertices, and the classification
            pinfo = []   # (outcome, first vertex index, last vertex index, common mask)
            for (code, last) in polys:
                outc[(typ, code)] += 1
                if typ == 0 or typ == 1: fv = last - size + 1
                elif typ == 2: fv = last - 2
                else: fv = last - 3
                if fv < 0:
                    mism += 1
                    continue
                cm = 0x3F
                for j in range(fv, last + 1): cm &= vm[j]
                pinfo.append((code, fv, last, cm))
                if code in (0, 4):
                    why['kept'] += 1
                    if cm: mism += 1          # a kept polygon must never be provably outside
                elif code == 6:
                    why['list full'] += 1
                elif cm:
                    why['all vertices provably beyond one plane'] += 1
                    planeOf[(cm & -cm).bit_length() - 1] += 1
                    if code == 1: why['  (of those: the engine culled it by winding first)'] += 1
                elif code == 1:
                    why['culled by winding, not provably outside'] += 1
                else:
                    # beyond one plane for the engine but not provably (margins), or really clipped to nothing
                    er = 0x3F
                    for j in range(fv, last + 1):
                        er &= engine_rej(xform(clips[verts[j][1]][0], *verts[j][0]))
                    why['outside for the engine, inside the proof margin' if er else 'clipped to nothing (no common plane)'] += 1
            if typ >= 2:
                # strips: the whole group as one unit only
                T['strip_verts'] += nv
                gm = 0x3F
                for v in vm: gm &= v
                if gm and not clipChanged and not any(v[4] for v in verts[1:]):
                    T['strip_verts_rej'] += nv
                continue
            # separate primitives: polygon k = vertices k*size .. k*size+size-1 (unless a list was full)
            np_ = nv // size
            if len(pinfo) != np_ or any(p[1] != k * size for k, p in enumerate(pinfo)):
                mism += 1
                continue
            T['sep_verts'] += np_ * size
            T['sep_polys'] += np_
            pent = [sum(verts[k * size + j][2] for j in range(size)) for k in range(np_)]
            T['sep_entries'] += sum(pent)
            # --- windows of K polygons, aligned at the group's start: the box against the clip matrix at its start ---
            for K in KS:
                for w0 in range(0, np_, K):
                    w1 = min(w0 + K, np_)
                    vs = verts[w0 * size:w1 * size]
                    winN[K][0] += 1
                    cid = vs[0][1]
                    if any(v[1] != cid for v in vs) or any(v[4] for v in vs[1:]) or not clips[cid][2]:
                        continue
                    lo = [min(v[0][c] for v in vs) for c in range(3)]
                    hi = [max(v[0][c] for v in vs) for c in range(3)]
                    if min(lo) < -32768 or max(hi) > 32767:
                        continue
                    if boxmask(clips[cid][1], lo, hi):
                        winN[K][1] += 1
                        winV[K] += len(vs)
                        winE[K] += sum(pent[w0:w1])
                        h = hash(tuple(v[3] for v in vs))
                        rep[K][0] += 1
                        if h in prevH[K]: rep[K][1] += 1
                        if h in seen[K]: rep[K][2] += 1
                        curH[K].add(h)
            # --- the whole group ---
            grpN[0] += 1
            cid = verts[0][1]
            if not clipChanged and not any(v[4] for v in verts[1:]) and clips[cid][2]:
                lo = [min(v[0][c] for v in verts) for c in range(3)]
                hi = [max(v[0][c] for v in verts) for c in range(3)]
                if min(lo) >= -32768 and max(hi) <= 32767 and boxmask(clips[cid][1], lo, hi):
                    grpN[1] += 1
                    grpV += nv
                    grpE += sum(pent)
                    h = hash(tuple(v[3] for v in verts))
                    repG[0] += 1
                    if h in prevG: repG[1] += 1
                    if h in seenG: repG[2] += 1
                    curG.add(h)
            # --- the online run: no table. EXEC: polygons executed; after one the engine rejected with a common
            # provable plane, SKIM(P): each following vertex tested against P (one form); when it fails, the planes
            # that hold for every vertex of the current polygon so far are tried (variant 'switch'); when none holds
            # the polygon's skimmed vertices are executed after all (replayed) and the mode is EXEC again. When the
            # skim ends at the group's end the last skimmed polygon is executed after all (its dead values: the stale
            # list entries and savedPolygon are the state file's) ---
            for variant in ('plain', 'switch'):
                vst = bytearray(np_ * size) if variant == 'switch' else None  # 0 executed, 1 skimmed
                mode = -1       # -1 EXEC, else the plane
                skim = repl = exe = 0
                sk_ent = 0
                run = 0
                lastSk = False  # the polygon before was skimmed (its dead values are owed)
                for k in range(np_):
                    code, fv, last, cm = pinfo[k]
                    if mode >= 0:
                        ok = True
                        cand = 0x3F
                        for j in range(fv, last + 1):
                            cand &= vm[j]
                            if not (vm[j] >> mode) & 1:
                                if variant == 'switch' and cand:
                                    mode = (cand & -cand).bit_length() - 1
                                    online[variant + '_switches'] += 1
                                else:
                                    ok = False
                                    repl += j - fv          # skimmed, executed after all
                                    exe += size - (j - fv)
                                    break
                        if ok:
                            skim += size
                            sk_ent += pent[k]
                            run += 1
                            lastSk = True
                            if vst is not None:
                                for j in range(fv, last + 1): vst[j] = 1
                            continue
                        runLens[min(run, 1 << 10).bit_length()] += run if variant == 'plain' else 0
                        run = 0
                        mode = -1
                        lastSk = False
                        online[variant + '_exits_vertex'] += 1
                    else:
                        exe += size
                        lastSk = False
                    # an executed polygon: rejected beyond a provable plane -> skim what follows
                    if code in (1, 2, 3) and cm:
                        mode = (cm & -cm).bit_length() - 1
                        online[variant + '_entries'] += 1
                if lastSk:
                    # the group ended in skim: the last skimmed polygon executed after all
                    skim -= size
                    sk_ent -= pent[np_ - 1]
                    repl += size
                    online[variant + '_exits_end'] += 1
                    if variant == 'plain': runLens[min(run, 1 << 10).bit_length()] += run
                    if vst is not None:
                        for j in range((np_ - 1) * size, np_ * size): vst[j] = 0
                if vst is not None:
                    for j in range(np_ * size): vstate[verts[j][5]] = vst[j]
                online[variant + '_skim'] += skim
                online[variant + '_skim_entries'] += sk_ent
                online[variant + '_replayed'] += repl
                online[variant + '_executed'] += exe
        for K in KS:
            seen[K] |= curH[K]
            prevH[K] = curH[K]
        seenG |= curG
        prevG = curG

    def per(v): return v / nswaps
    print('per swap (%d swaps): %.0f FIFO entries in %.0f commands, %.0f vertices in %.0f polygons; groups: %.1f triangles, '
          '%.1f quads, %.1f triangle strips, %.1f quad strips' % (nswaps, per(T['entries']), per(T['cmds']), per(T['verts']),
          per(T['polys']), per(T['groups0']), per(T['groups1']), per(T['groups2']), per(T['groups3'])))
    print('  vertices by type: triangles %.0f, quads %.0f, triangle strips %.0f, quad strips %.0f; groups with a clip-matrix '
          'change inside %.2f, with another command between vertices %.2f; vertices under an untame matrix %d; '
          'classification mismatches %d' % (per(T['verts0']), per(T['verts1']), per(T['verts2']), per(T['verts3']),
          per(T['clipchg_groups']), per(T['othercmd_groups']), untame, mism))
    names = {0: 'kept inside', 1: 'culled', 2: 'outside one X/Y plane', 3: 'clipped to nothing', 4: 'clipped, kept', 6: 'list full'}
    print('polygon outcomes in the engine, per swap:')
    for code in (0, 4, 1, 2, 3, 6):
        tot = sum(v for (t, c), v in outc.items() if c == code)
        if tot: print('  %-24s %8.1f  (%.1f%%)   by type tri/quad/tstrip/qstrip: %s' % (names[code], per(tot), 100.0 * tot / max(1, T['polys']),
                      ' '.join('%.1f' % per(outc[(t, code)]) for t in range(4))))
    print('why (the proof\'s view), per swap:')
    for k, v in sorted(why.items(), key=lambda kv: -kv[1]):
        print('  %-58s %8.1f  (%.1f%% of polygons)' % (k, per(v), 100.0 * v / max(1, T['polys'])))
    print('  the first provable plane of those: ' + ', '.join('%s %.1f' % (('x<-w', 'x>w', 'y<-w', 'y>w', 'z<-w', 'z>w')[p], per(v)) for p, v in sorted(planeOf.items())))
    sv_, se_ = T['sep_verts'], T['sep_entries']
    print('separate triangles and quads: %.0f vertices (%.1f%% of all), %.0f of the FIFO entries (%.1f%% of all)' % (per(sv_), 100.0 * sv_ / T['verts'], per(se_), 100.0 * se_ / T['entries']))
    print('box test per unit (unit = K consecutive separate polygons of a group; the box of its vertices, the clip matrix at its start):')
    print('  %6s %10s %10s %12s %12s %12s %12s %10s' % ('K', 'units/swap', 'rejected', 'vertices', '% of all v', 'entries', 'same as prev', 'distinct'))
    for K in KS:
        print('  %6d %10.1f %10.1f %12.1f %11.1f%% %12.1f %11.1f%% %10d' % (K, per(winN[K][0]), per(winN[K][1]), per(winV[K]), 100.0 * winV[K] / T['verts'],
              per(winE[K]), 100.0 * rep[K][1] / max(1, rep[K][0]), len(seen[K])))
    print('  %6s %10.1f %10.1f %12.1f %11.1f%% %12.1f %11.1f%% %10d' % ('group', per(grpN[0]), per(grpN[1]), per(grpV), 100.0 * grpV / T['verts'], per(grpE),
          100.0 * repG[1] / max(1, repG[0]), len(seenG)))
    print('  strips as whole groups: %.1f of %.1f strip vertices in rejected groups' % (per(T['strip_verts_rej']), per(T['strip_verts'])))
    print('online run (no table; separate polygons): per swap')
    for variant in ('plain', 'switch'):
        s, r, e = online[variant + '_skim'], online[variant + '_replayed'], online[variant + '_executed']
        print('  %-7s skimmed %.1f vertices (%.1f%% of all, %.1f FIFO entries), skimmed then executed after all %.1f, executed %.1f; '
              'skims started %.1f, ended by a vertex %.1f, by the group\'s end %.1f, plane switches %.1f' % (variant, per(s), 100.0 * s / T['verts'],
              per(online[variant + '_skim_entries']), per(r), per(e - r), per(online[variant + '_entries']), per(online[variant + '_exits_vertex']),
              per(online[variant + '_exits_end']), per(online[variant + '_switches'])))
    print('  polygons skimmed by run length (plain; run of 2^(n-1)..2^n-1 polygons: polygons per swap): ' +
          ' '.join('%d:%.0f' % (b, per(v)) for b, v in sorted(runLens.items())))
    print('  vertices by group size (2^(n-1)..2^n-1 vertices: vertices per swap): ' + ' '.join('%d:%.0f' % (b, per(v)) for b, v in sorted(grpSizes.items())))
    # ---- the stretches: a run of GXFIFO words with no other call between (a DMA chunk; CPU stores in a row). A
    # vertex's entry (executed entry number e, 1-based) is pushed entry e - fifo0; stretch i holds the pushed entries
    # (P[i-1], P[i]]. Over the analysed vertices: stretches by what the online run ('switch') does in them ----
    import bisect
    ends = [p for p, w in stretches]
    cnt = {}
    for e in allv:
        si = bisect.bisect_left(ends, e - fifo0)
        c = cnt.setdefault(si, [0, 0])
        c[1 if vstate.get(e) else 0] += 1
    hist = collections.Counter()
    for si, (ex, sk) in cnt.items():
        w = stretches[si][1] if si < len(stretches) else 0
        cls = 'dma' if w >= 100 else 'mid' if w >= 16 else 'short'
        hist[(cls, 'all skimmed' if ex == 0 else 'all executed' if sk == 0 else 'mixed')] += 1
        hist[(cls, 'n')] += 1
        hist[(cls, 'v_ex')] += ex
        hist[(cls, 'v_sk')] += sk
        if ex and sk: hist[(cls, 'mixed_ex')] += ex
    wl = collections.Counter(w for p, w in stretches)
    print('stretches (a run of GXFIFO words with no other call between): %.1f per swap in all; by words: %s' % (len(stretches) / (nf - 1.0),
          ' '.join('%d:%.1f' % (w, c / (nf - 1.0)) for w, c in sorted(wl.items()) if c / (nf - 1.0) >= 1.0)))
    for cls, nm in (('dma', '100 words or more'), ('mid', '16-99 words'), ('short', 'under 16 words')):
        if not hist[(cls, 'n')]: continue
        print('  stretches of %s that hold vertices: %.1f per swap: every vertex skimmed in %.1f, every vertex executed in %.1f, '
              'mixed in %.1f (%.1f executed vertices each); vertices executed %.1f, skimmed %.1f' % (nm, per(hist[(cls, 'n')]),
              per(hist[(cls, 'all skimmed')]), per(hist[(cls, 'all executed')]), per(hist[(cls, 'mixed')]),
              hist[(cls, 'mixed_ex')] / max(1, hist[(cls, 'mixed')]), per(hist[(cls, 'v_ex')]), per(hist[(cls, 'v_sk')])))


main()
