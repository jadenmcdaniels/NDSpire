"""fe_e2e: the PC frontend's frame hashes with the fast CPU on (--hashes: "fhash N top=H bottom=H") against the headless
runner's (hash=all) for the same frames: boot -> the state load -> after Restart game. Arguments: the frontend's log,
the headless runs `slices=1 jit=1` from boot and from the frontend's state file, and the exact-mode run from boot (to
show the frames tell the two timings apart). Prints the counts; exit 0 when every compared top hash is equal, each part
has at least MIN frames and the boot parts differ from exact mode somewhere."""
import re
import sys

MIN = 100


def frames(path, pat):
    out = {}
    for line in open(path):
        m = re.match(pat, line)
        if m and m.group(2) != '-':
            out[int(m.group(1))] = m.group(2)
    return out


log, boot, load, exact = sys.argv[1:5]
A = frames(boot, r'frame (\d+) top=(\S+)')
B = frames(load, r'frame (\d+) top=(\S+)')
C = frames(exact, r'frame (\d+) top=(\S+)')
parts = [[], [], []]
part = 0
for line in open(log):
    if line.startswith('state load slot 1: 0'):
        part = 1
    elif line.startswith('reset: 0'):
        part = 2
    m = re.match(r'fhash (\d+) top=(\S+)', line)
    if m and m.group(2) != '-':
        parts[part].append((int(m.group(1)), m.group(2)))
ok = True
for name, p, ref in (('boot', parts[0], A), ('after the load', parts[1], B), ('after the reset', parts[2], A)):
    same = sum(1 for f, h in p if f in ref and ref[f] == h)
    other = sum(1 for f, h in p if f in ref and ref[f] != h)
    differ = sum(1 for f, h in p if f in C and C[f] != h)
    print('%s: %d frames (%d..%d), %d equal, %d different; %d differ from exact mode'
          % (name, len(p), p[0][0] if p else -1, p[-1][0] if p else -1, same, other, differ))
    ok = ok and other == 0 and same >= MIN and same == len(p) and (name == 'after the load' or differ > 0)
sys.exit(0 if ok else 1)
