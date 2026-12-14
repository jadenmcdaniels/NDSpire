#!/usr/bin/env python3 -I
"""Check a WAV from the headless runner (wav=FILE): per-second RMS and peak, clipping, DC, channel balance, the
strongest frequency and the spectral flatness per second (near 1 = noise, near 0 = tonal/music), and a spectrogram PNG.
Pure Python (no numpy). Usage: tools/audio/wavcheck.py FILE.wav [OUT.png]"""
import array, math, struct, sys

def fft(re, im):
    n = len(re); j = 0
    for i in range(1, n):
        bit = n >> 1
        while j & bit: j ^= bit; bit >>= 1
        j ^= bit
        if i < j: re[i], re[j] = re[j], re[i]; im[i], im[j] = im[j], im[i]
    ln = 2
    while ln <= n:
        ang = -2 * math.pi / ln; wr, wi = math.cos(ang), math.sin(ang)
        for i in range(0, n, ln):
            cr, ci = 1.0, 0.0
            for k in range(ln // 2):
                a, b = i + k, i + k + ln // 2
                tr = re[b] * cr - im[b] * ci; ti = re[b] * ci + im[b] * cr
                re[b] = re[a] - tr; im[b] = im[a] - ti; re[a] += tr; im[a] += ti
                cr, ci = cr * wr - ci * wi, cr * wi + ci * wr
        ln <<= 1

def mag(x, off, n=1024):
    w = [x[off + i] * (0.5 - 0.5 * math.cos(2 * math.pi * i / n)) for i in range(n)]
    im = [0.0] * n
    fft(w, im)
    return [math.hypot(w[i], im[i]) for i in range(n // 2)]

def main():
    d = open(sys.argv[1], 'rb').read()
    assert d[:4] == b'RIFF' and d[8:12] == b'WAVE'
    ch, rate = struct.unpack('<HI', d[22:28])
    bits = struct.unpack('<H', d[34:36])[0]
    n = struct.unpack('<I', d[40:44])[0] // 4
    a = array.array('h'); a.frombytes(d[44:44 + n * 4])
    L, R = a[0::2], a[1::2]
    print('%s: %d Hz, %d ch, %d bit, %d frames = %.2f s' % (sys.argv[1], rate, ch, bits, n, n / rate))
    print('peak L %d R %d, clipped samples (|s|>=32767): %d, DC L %.1f R %.1f' % (
        max(map(abs, L)), max(map(abs, R)), sum(1 for s in a if abs(s) >= 32767), sum(L) / n, sum(R) / n))
    print('sec   rms_dBFS  peakL  peakR  main_freq_Hz  flatness')
    spec = []
    for s in range(int(n / rate)):
        o = s * rate
        seg = [(L[i] + R[i]) / 2 for i in range(o, o + rate)]
        rms = math.sqrt(sum(v * v for v in seg) / rate)
        # average magnitude spectrum of 16 windows
        acc = [0.0] * 512
        for k in range(16):
            m = mag(seg, k * 1024)
            for i in range(512): acc[i] += m[i]
        top = max(range(2, 512), key=lambda i: acc[i])
        gm = math.exp(sum(math.log(acc[i] + 1e-9) for i in range(2, 512)) / 510); am = sum(acc[2:]) / 510
        print('%3d  %8.1f  %5d  %5d  %9.0f  %9.3f' % (s, 20 * math.log10(max(rms, 1e-9) / 32768),
              max(map(abs, L[o:o + rate])), max(map(abs, R[o:o + rate])), top * rate / 1024, gm / am if am else 0))
    if len(sys.argv) > 2:
        from PIL import Image
        mono = [(L[i] + R[i]) / 2 for i in range(n)]
        cols = min(n // 1024 - 1, 1280)
        step = max(1, (n // 1024 - 1) // cols) if cols else 1
        img = Image.new('L', (cols, 256))
        for c in range(cols):
            m = mag(mono, c * step * 1024)
            for y in range(256):
                v = (m[y * 2] + m[y * 2 + 1]) / 2
                img.putpixel((c, 255 - y), max(0, min(255, int(40 * math.log10(v + 1)))))
        img.resize((cols, 512)).save(sys.argv[2])
        print('spectrogram %s: x = time (%.1f ms per column), y = 0..%d Hz' % (sys.argv[2], step * 1024000 / rate, rate // 2))

main()
