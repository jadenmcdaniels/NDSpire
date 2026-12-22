#!/usr/bin/env python3
"""slice.py: a bench scene made small enough to send to the calculator for one job (docs/CALC-AUTOTEST.md).

  tools/calib/slice.py [--states DIR] [--out DIR] [NAME...]     default: every scene of games.txt and heldout.txt

A scene reads little of its game. The autotest's runner (make arm-autotest) plays it under qemu from its state and
lists every read; the game's other pages are made zeros, and tools/ndz.py packs the rest: a few MB. The slice is then
played too, and must give the full game's pictures (every frame's) and sound, or it is not kept.
Into DIR/NAME (default build/calib/slices): ndcut_NAME.ndz.tns, .state.tns, .keys.tns, job.txt, want.txt (the result's
"done" line). They hold parts of your own game dumps: never commit or share them.
DIR of the states: a run folder of tools/speed/bench.sh (NAME/boot.state)."""
import argparse, os, re, shutil, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import gamedb, ndz

QEMU = os.environ.get("QEMU", os.path.expanduser("~/nspire/build/tools/qemu-plugins/qemu-10.2.1/build/qemu-arm"))
ELF = os.path.join(ROOT, "build/arm-autotest/nds4nspire.elf")
PAGE = ndz.PAGE
PRE = "ndcut_"   # every file's name on the calculator starts so: never that of a game which is there
AHEAD = 2   # pages the reader takes ahead of a run (romsrc.c RA_PAGES)


def shipped():
    text = open(os.path.join(ROOT, "tools/speed/shipped.txt")).read()
    return [w for l in text.splitlines() if not l.startswith("#") for w in l.split()] + ["cache=2M"]   # (3M: a second run in the same server found no 443 KB for the display-list cache)


def scenes():
    out = {}
    for f in ("games.txt", "heldout.txt"):
        for l in open(os.path.join(ROOT, "tools/speed", f)):
            w = l.split()
            if l.startswith("#") or len(w) < 5:
                continue
            keys = [x[5:] for x in w[4:] if x.startswith("args=")]
            out[w[0]] = dict(rom=os.path.join(ROOT, "build/roms", w[1]), frames=int(w[2]), measure=int(w[3]),
                             keys=os.path.join(ROOT, keys[0]) if keys else None, heldout=f == "heldout.txt")
    return out


def play(cwd, rom, s, extra):
    """The scene's result ("done" line). Files by short names: qemu's guest drops a command line over 255 bytes."""
    with open(os.path.join(cwd, "args"), "w") as f:
        f.write("\n".join(["measure=%d" % s["measure"], "loadstate=state"] + shipped() + extra) + "\n")
        if s["keys"]:
            f.write(open(s["keys"]).read())
    r = subprocess.run([QEMU, "-cpu", "arm926", ELF, rom, str(s["frames"]), "args=args"], cwd=cwd, capture_output=True,
                       text=True, errors="replace")
    done = [l for l in r.stdout.splitlines() if l.startswith("done ")]
    if r.returncode or not done:
        raise RuntimeError("exit %d: %s" % (r.returncode, (r.stderr or r.stdout).strip()[-300:]))
    return done[0]


def one(name, s, states, outdir):
    d = os.path.join(outdir, name)
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    state = os.path.join(states, name, "boot.state")
    if not os.path.exists(state):
        return "%s: no %s" % (name, state)
    shutil.copy(state, os.path.join(d, "state"))
    full = os.path.join(d, "full.nds")
    os.symlink(os.path.realpath(s["rom"]), full)
    want = play(d, "full.nds", s, ["romtrace=trace"])
    pictures = play(d, "full.nds", s, ["hash=all"])   # (a timed run hashes the sound, and the pictures before its frames only)
    rom = open(full, "rb").read()
    size = len(rom)
    keep = {0, 1}
    for l in open(os.path.join(d, "trace")):
        if l[0] == "#":
            continue
        _, off, n = map(int, l.split())
        if n and off < size:
            keep.update(range(off // PAGE, min(off + n - 1, size - 1) // PAGE + 1 + AHEAD))
    cut = bytearray(size)
    for p in keep:
        cut[p * PAGE:(p + 1) * PAGE] = rom[p * PAGE:(p + 1) * PAGE]
    boff = int.from_bytes(rom[0x68:0x6C], "little")
    cut[boff:boff + ndz.BANNER] = rom[boff:boff + ndz.BANNER]
    stream, _ = ndz.pack(bytes(cut[:size]), gamedb.default_blob())
    small = os.path.join(d, PRE + name + ".ndz.tns")
    open(small, "wb").write(stream)
    got = play(d, os.path.basename(small), s, [])
    got_pictures = play(d, os.path.basename(small), s, ["hash=all"])
    for f in ("trace", "full.nds", "args"):
        os.remove(os.path.join(d, f))
    if got != want or got_pictures != pictures:
        shutil.rmtree(d)
        return "%s: FAILED, the slice does not play as the game\n  %s\n  %s" % (name, want + "\n  " + pictures, got + "\n  " + got_pictures)
    os.rename(os.path.join(d, "state"), os.path.join(d, PRE + name + ".state.tns"))
    job = "%s.ndz.tns %d measure=%d loadstate=%s.state.tns" % (PRE + name, s["frames"], s["measure"], PRE + name)
    if s["keys"]:
        shutil.copy(s["keys"], os.path.join(d, PRE + name + ".keys.tns"))
        job += " args=%s.keys.tns" % (PRE + name)
    open(os.path.join(d, "job.txt"), "w").write(job + "\n" + " ".join(shipped()) + "\n")
    open(os.path.join(d, "want.txt"), "w").write(want + "\n")
    return "%s: %d of %d pages, %.2f MB, state %.2f MB%s" % (name, len(keep), size // PAGE, len(stream) / 1e6,
           os.path.getsize(state) / 1e6, " (held out)" if s["heldout"] else "")


def main():
    ap = argparse.ArgumentParser(usage=__doc__)
    ap.add_argument("names", nargs="*")
    ap.add_argument("--states", default=os.path.join(ROOT, "build/speed-arm/runs"))
    ap.add_argument("--out", default=os.path.join(ROOT, "build/calib/slices"))
    a = ap.parse_args()
    all_ = scenes()
    bad = [n for n in a.names if n not in all_]
    if bad:
        sys.exit("no scene " + " ".join(bad))

    def guarded(n):
        try:
            return one(n, all_[n], a.states, a.out)
        except (RuntimeError, OSError) as e:
            shutil.rmtree(os.path.join(a.out, n), ignore_errors=True)
            return "%s: FAILED, %s" % (n, e)
    with ThreadPoolExecutor(4) as ex:
        res = list(ex.map(guarded, a.names or all_))
    print("\n".join(res))
    sys.exit(any("FAILED" in r or ": no " in r for r in res))


if __name__ == "__main__":
    main()
