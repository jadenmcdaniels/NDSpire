"""fe_sound: what the fake USB adapter took from the device's ring (raw s16 stereo at RATE) against a reference made
here from the core's own PCM (the headless runner's 32728 Hz WAV): the frontend's volume (s * gain >> 12, gain from
the 0..20 table) and its integer linear resampler (16.16 phase), written again in Python from src/app/audio.c's
description, not shared with it. The device stream is the reference's frames in order, in a few segments (not
playing in the first second under Auto, the menu, the priming's drop): each segment must equal the reference
byte for byte.
  python3 -I devcmp.py CORE.wav DEV.raw RATE VOLUME START
(START: the core frame at which the frontend started its resampler for this device rate, from its log line
"audio: device rate R from core frame N")
prints "segments N matched M of R unmatched U rms X" and exits 0."""
import struct, sys

GAINS = [0, 10, 41, 92, 164, 256, 369, 502, 655, 829, 1024, 1239, 1475, 1731, 2007, 2304, 2621, 2959, 3318, 3697, 4096]


def wav_frames(path):
    d = open(path, "rb").read()
    i = d.index(b"data") + 8
    n = (len(d) - i) // 4
    return struct.unpack("<%dh" % (2 * n), d[i:i + 4 * n])


def reference(pcm, rate, vol):
    g = GAINS[vol]
    if vol < 20:
        pcm = [max(-32768, min(32767, (s * g) >> 12)) for s in pcm]
    n = len(pcm) // 2
    if rate == 32728:
        return pcm
    step = (32728 << 16) // rate
    out = []
    prev = [0, 0]
    cur = [pcm[0], pcm[1]]
    phase = 0x10000
    i = 1
    while True:
        while phase < 0x10000:
            f = phase >> 1
            for c in (0, 1):
                out.append(prev[c] + (((cur[c] - prev[c]) * f) >> 15))
            phase += step
        if i >= n:
            break
        phase -= 0x10000
        prev = cur
        cur = [pcm[2 * i], pcm[2 * i + 1]]
        i += 1
    return out


def main():
    core, dev, rate, vol, start = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4]), int(sys.argv[5])
    ref = reference(wav_frames(core)[2 * start:], rate, vol)
    rb = struct.pack("<%dh" % len(ref), *ref)
    db = open(dev, "rb").read()
    db = db[:len(db) // 4 * 4]
    segs = matched = unmatched = 0
    pos = 0      # bytes of db
    at = 0       # bytes of rb: segments come in order
    while pos < len(db):
        probe = db[pos:pos + 256]
        k = rb.find(probe, at)
        if k < 0 or k % 4:
            unmatched += len(db) - pos   # (no resync: one unmatched frame already fails the test)
            break
        segs += 1
        j = 0
        step = 1 << 16                 # the equal stretch, found by halving steps (byte compares are slow in Python)
        while step >= 4:
            if db[pos + j:pos + j + step] == rb[k + j:k + j + step] and pos + j + step <= len(db):
                j += step
            else:
                step //= 2
        while pos + j < len(db) and k + j < len(rb) and db[pos + j] == rb[k + j]:
            j += 1
        j -= j % 4
        matched += j
        pos += j
        at = k + j
    sq = 0
    vals = struct.unpack("<%dh" % (len(db) // 2), db) if db else ()
    for v in vals[::7]:
        sq += v * v
    rms = int((sq / max(1, len(vals[::7]))) ** 0.5)
    print("segments %d matched %d of %d unmatched %d rms %d" % (segs, matched // 4, len(db) // 4, unmatched // 4, rms))


main()
