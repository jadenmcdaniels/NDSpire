#!/usr/bin/env python3
"""Compares two 16-bit stereo WAVs sample by sample (spu2, DEVNOTES "Sound mixed in batches": the PCM of a batch
size against one mix per sample).

    pcm_diff.py A.wav B.wav [SKIP]

Prints the stereo frames compared, the frames and the single samples (L or R) that differ, the largest difference
and the first differing frame (its DS frame at 547.06 samples a frame). SKIP: frames left out at the start.
Pure Python (wave, array); run it with python3 -I."""
import array
import sys
import wave


def read(path):
    w = wave.open(path, 'rb')
    if w.getsampwidth() != 2 or w.getnchannels() != 2:
        sys.exit('%s: not 16-bit stereo' % path)
    a = array.array('h')
    a.frombytes(w.readframes(w.getnframes()))
    w.close()
    if sys.byteorder != 'little':
        a.byteswap()
    return a


def main():
    a, b = read(sys.argv[1]), read(sys.argv[2])
    skip = int(sys.argv[3]) * 2 if len(sys.argv) > 3 else 0
    n = min(len(a), len(b))
    frames = samples = 0
    big = 0
    first = -1
    for i in range(skip, n, 2):
        d0, d1 = a[i] - b[i], a[i + 1] - b[i + 1]
        if d0 or d1:
            frames += 1
            samples += (d0 != 0) + (d1 != 0)
            big = max(big, abs(d0), abs(d1))
            if first < 0:
                first = i // 2
    print('frames %d (lengths %d / %d), differing frames %d, differing samples %d, largest difference %d, first at '
          'frame %s' % ((n - skip) // 2, len(a) // 2, len(b) // 2, frames, samples, big,
                        '-' if first < 0 else '%d (DS frame %.0f)' % (first, first / 547.06)))


main()
