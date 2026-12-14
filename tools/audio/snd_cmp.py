#!/usr/bin/env python3
"""Compare two headless WAVs (32,728 Hz stereo s16): the real ARM7 sound driver against the audible SND HLE.
  tools/audio/snd_cmp.py REAL.wav HLE.wav [FROM_FRAME TO_FRAME]     (DS frames of 560,190 cycles; default: all)
The HLE's periodic iteration is not in phase with the real driver's timer alarm (both every 174,592 cycles), so
sequenced notes can come up to 5.2 ms apart: the script reports the samples as they are (identical or not, max and
RMS error and where), then the same after the best whole-window lag within +-256 samples (7.8 ms; searched on every
4th sample of at most 400,000), and the loudness envelopes (RMS over 1,024-sample windows): their correlation and
largest relative difference. Standard library only (no numpy on the build machine)."""
import sys, wave, array, math

def load(p):
    w = wave.open(p, 'rb')
    assert w.getnchannels() == 2 and w.getsampwidth() == 2, p
    a = array.array('h')
    a.frombytes(w.readframes(w.getnframes()))
    if sys.byteorder != 'little':
        a.byteswap()
    return a

def stats(a, b, n, oa, ob):
    """max |a-b|, rms, first index of the max over n stereo samples from sample offsets oa / ob"""
    mx, at, ss = 0, 0, 0
    xa, xb = a[oa * 2:(oa + n) * 2], b[ob * 2:(ob + n) * 2]
    for i, (x, y) in enumerate(zip(xa, xb)):
        d = x - y
        ss += d * d
        if d < 0:
            d = -d
        if d > mx:
            mx, at = d, i >> 1
    return mx, math.sqrt(ss / max(1, len(xa))), at

def rms(a):
    return math.sqrt(sum(x * x for x in a) / max(1, len(a)))

def main():
    a, b = load(sys.argv[1]), load(sys.argv[2])
    na, nb = len(a) // 2, len(b) // 2
    n = min(na, nb)
    lo, hi = 0, n
    if len(sys.argv) > 4:
        spf = 560190 / 1024.0
        lo, hi = int(int(sys.argv[3]) * spf), min(n, int(int(sys.argv[4]) * spf))
    a, b = a[lo * 2:hi * 2], b[lo * 2:hi * 2]
    n = hi - lo
    ra, rb = rms(a), rms(b)
    mx, err, at = stats(a, b, n, 0, 0)
    print("samples %d (%d real, %d hle in the files) rms real %.1f hle %.1f" % (n, na, nb, ra, rb))
    print("lag 0: identical=%s max_err=%d rms_err=%.1f at_sample=%d (%.2f s)" % (mx == 0, mx, err, lo + at, (lo + at) / 32728.0))
    if mx == 0:
        return
    m = min(n, 400000)
    ma = [a[i * 2] + a[i * 2 + 1] for i in range(0, m)]
    mb = [b[i * 2] + b[i * 2 + 1] for i in range(0, m)]
    best = None
    for lag in range(-256, 257):
        if lag >= 0:
            c = sum(x * y for x, y in zip(ma[lag::4], mb[0:m - lag:4]))
        else:
            c = sum(x * y for x, y in zip(ma[0:m + lag:4], mb[-lag::4]))
        if best is None or c > best[0]:
            best = (c, lag)
    lag = best[1]
    k = n - abs(lag)
    mx, err, at = stats(a, b, k, max(lag, 0), max(-lag, 0))
    snr = 20 * math.log10(ra / err) if err > 0 and ra > 0 else float('inf')
    print("best lag %d samples (%.2f ms): max_err=%d rms_err=%.1f snr=%.1f dB at_sample=%d (%.2f s)" %
          (lag, lag * 1000 / 32728.0, mx, err, snr, lo + at, (lo + at) / 32728.0))
    w = 1024
    k = n // w
    ea = [rms(a[i * w * 2:(i + 1) * w * 2]) for i in range(k)]
    eb = [rms(b[i * w * 2:(i + 1) * w * 2]) for i in range(k)]
    cor = 1.0
    if k > 2:
        ma_, mb_ = sum(ea) / k, sum(eb) / k
        va, vb = sum((x - ma_) ** 2 for x in ea), sum((y - mb_) ** 2 for y in eb)
        if va > 0 and vb > 0:
            cor = sum((x - ma_) * (y - mb_) for x, y in zip(ea, eb)) / math.sqrt(va * vb)
    rel = [abs(x - y) / max(x, y, 64.0) for x, y in zip(ea, eb)]
    j = max(range(k), key=lambda i: rel[i]) if k else 0
    if k:
        print("envelope (%d windows of 1024): correlation %.5f, mean |diff| %.1f, worst relative diff %.3f at %.2f s (real %.0f hle %.0f)" %
              (k, cor, sum(abs(x - y) for x, y in zip(ea, eb)) / k, rel[j], (lo + j * w) / 32728.0, ea[j], eb[j]))

main()
