#!/usr/bin/env python3
"""Model against calculator (issue #10): how far the speed model's ms per DS frame are from the calculator's, over the
same frames of the same build with the same settings.

  tools/calib/drift.py LABEL SCENE=LOG [SCENE=LOG ...] [--runs DIR] [--threshold PCT] [--record FILE]

Model: the run build/speed-arm/runs/LABEL/SCENE (--runs: another runs folder) that
  ENGINE=core tools/speed/bench.sh LABEL SCENE
made (or tools/speed/calc_speed.sh LABEL/SCENE ... with more harness arguments: jit=1 r3d=fast spusilent=1 ...). Its
figure is the cache model's cycles of each timed frame (model.out's "frames" line) at the report's MHz.
Calculator: LOG is the logger file (nds4nspire_log.txt.tns) after SETTINGS > MORE > SPEED TEST ran on SCENE's bench
save state. The newest speed test of SCENE's game whose way 1 (every frame drawn, both screens) finished, shares
frames with the model's timed ones and ran the model's build and settings is taken; one LOG can hold several scenes' tests. Its figure is the buckets the
model runs (MODELLED below: not the ROM reads, the presentation, the audio output, the input or the pacing) of the
interval lines inside the model's timed frames, less the time of the bucket switches themselves (the header's ns a
switch), which the model's run does not make. Not taken off: the speed test's task wrapper (an extra call and a counter
for each scheduler task, src/prof/prof_core.cpp), whose cost a task the log does not give; it makes the calculator's
figure a little high, the error a little low.
Both figures are means over the same frames: those of the calculator's intervals that lie whole inside the model's
timed frames. Error = model/calculator - 1.

A scene gives no row, and the exit status is 1 (before 2: a missing scene is never hidden by another's drift), when the two sides did not measure the same thing:
  - the run is not this repo's core (ENGINE=noods measures unmodified NooDS) or is a present-model run (lcd=device:
    tools/calib/buckets.py compares those by bucket), or it draws less than way 1 does (render=N, shown=top|bottom);
  - the log's game is not the run's ROM (the header's game code and name), or it has no finished way 1 for it;
  - fewer than MIN_FRAMES frames in common (the test must start at the bench save state, before the timed frames end);
  - the scene's key script presses something between the state and the last compared frame: the speed test replays no
    input (the bench .tns of issue #10 will);
  - the builds differ (the log's "build", the run's RUN/build that tools/speed/calc_speed.sh writes), the CPU clocks
    differ by more than 2% (the log's measured MHz, the report's), or the CPU mode (jit=), the 3D mode (r3d=) or the
    sound (audio=, spusilent=) differ from the log's "H settings" and "H sound" lines.

--record FILE (default docs/DRIFT.md): append one row per scene to its table, so the error is tracked across merges.
--threshold PCT (default 10): exit status 2 when any scene's error is beyond +-PCT: time to recalibrate
  (tools/calc_speed/calibrate.py).
"""
import datetime
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.dirname(HERE))
import proflog  # noqa: E402

MIN_FRAMES = 100
# the calculator's buckets that the headless model run also runs (proflog.GROUPS: a group with model subsystems; the
# frontend group's pres, aud and input have no model figure)
MODELLED = [b for name, ours, theirs in proflog.GROUPS if theirs and name != "frontend" for b in ours]
HEADER = ("| date | build | label | scene | frames | model ms | calculator ms | error |\n"
          "|---|---|---|---|---|---|---|---|\n")


class Skip(Exception):
    """Why a scene gives no row."""


def words(path, run, depth=0):
    """A harness arguments file's words with args=FILE replaced by FILE's words, as src/fe/headless_main.c reads
    them (a word starting with # ends its file). A relative FILE is looked up in the repo that made the run (RUN/r)."""
    out = []
    with open(path) as f:
        for w in f.read().split():
            if w.startswith("#"):
                break
            if not w.startswith("args="):
                out.append(w)
                continue
            p = w[5:]
            if not os.path.isabs(p):
                p = next((c for c in (os.path.join(run, "r", p), os.path.join(ROOT, p)) if os.path.exists(c)), p)
            if depth >= 8 or not os.path.exists(p):
                raise Skip("cannot read the harness arguments " + w)
            out += words(p, run, depth + 1)
    return out


def last(args, key, default=None):
    v = [a[len(key) + 1:] for a in args if a.startswith(key + "=")]
    return v[-1] if v else default


def on(value):
    """A harness argument's value as atoi reads it: on unless 0 or no number."""
    m = re.match(r"\s*[-+]?\d+", value or "")
    return bool(m) and int(m.group()) != 0


def key_frames(args):
    """(first, last) frame of every keys= item (a period only thins the frames in between)."""
    out = []
    for a in args:
        if not a.startswith("keys="):
            continue
        for item in a[5:].split(","):
            m = re.match(r"(\d+)(?:-(\d+))?:", item)
            if not m:
                raise Skip("cannot read " + a)
            out.append((int(m.group(1)), int(m.group(2) or m.group(1))))
    return out


def rom_id(path):
    """The game code and name as the log's "H game" line prints them (src/app/proflog.c proflog_game_open)."""
    try:
        with open(path, "rb") as f:
            h = f.read(16)
    except OSError:
        h = b""
    if len(h) < 16:
        raise Skip("cannot read the ROM's header from " + path)
    code = "".join(chr(c) if 0x20 <= c < 0x7F else "?" for c in h[12:16])
    name = "".join(chr(c) if 0x20 <= c < 0x7F else " " for c in h[:12]).rstrip(" ")
    return code, name


def read_model(run):
    """The model run: its timed frames' cycles, its MHz and what it ran."""
    def text(name, why=""):
        try:
            with open(os.path.join(run, name)) as f:
                return f.read()
        except OSError:
            raise Skip("no %s in %s%s" % (name, run, why)) from None

    engine = text("engine").strip()
    if engine != "core":
        raise Skip("an ENGINE=%s run: it measures unmodified NooDS, not the program on the calculator "
                   "(bench with ENGINE=core)" % engine)
    text("args.txt")
    args = words(os.path.join(run, "args.txt"), run)
    if "lcd=device" in args:
        raise Skip("a present-model run (lcd=device): tools/calib/buckets.py compares it by bucket")
    render, shown = last(args, "render", "1"), last(args, "shown", "both")
    if render != "1" or shown != "both":
        raise Skip("the run has render=%s shown=%s: the speed test's way 1 draws every frame, both screens"
                   % (render, shown))
    measure = last(args, "measure")
    cycles = [line.split()[1:] for line in text("model.out").split("\n") if line.startswith("frames ")]
    if measure is None or not measure.isdecimal() or not cycles or not cycles[0]:
        raise Skip("no timed frames in %s (measure= in args.txt, the \"frames\" line of model.out)" % run)
    mhz = re.search(r"at (\d+(?:\.\d+)?) MHz, CPI", text("report.txt"))
    if not mhz:
        raise Skip("no \"at N MHz\" line in %s/report.txt" % run)
    build = text("build", " (a run from before tools/speed/calc_speed.sh wrote it, or one that failed: bench again)"
                 ).strip()
    if build == "unknown" or build.endswith("+"):
        raise Skip("the run's build is %s: %s" % (build, "a prebuilt or another binary (NDS_BENCH_PREBUILT, CORE_ARMBIN)"
                   if build == "unknown" else "uncommitted changes, which no build id tells apart (commit, then bench)"))
    # the frame the run's state was saved at (calc_speed.sh's state=S: args_state.txt), -1: the run booted, or its
    # state came from a checkpoint whose frame is not known (every key then counts)
    state = -1
    if last(args, "loadstate") and os.path.exists(os.path.join(run, "args_state.txt")):
        saved = (last(words(os.path.join(run, "args_state.txt"), run), "savestate") or "").split(":")[0]
        state = int(saved) if saved.isdecimal() else -1
    audio = any(on(a[6:]) for a in args if a.startswith("audio=")) or last(args, "wav") is not None
    return {
        "first": int(measure), "cycles": list(map(int, cycles[0])), "mhz": float(mhz.group(1)), "state": state,
        "keys": key_frames(args), "build": build, "rom": rom_id(os.path.join(run, "rom.nds")),
        "jit": on(last(args, "jit")), "r3d": last(args, "r3d", "exact"),
        "sound": "silent" if on(last(args, "spusilent")) else "mixing" if audio else "not mixed",
    }


def header(run, pattern):
    for h in run["header"]:
        m = re.search(pattern, h)
        if m:
            return m
    return None


def speed_tests(run):
    """The run's speed tests with a finished way 1, in order: (way 1's first frame, its interval lines)."""
    out, start = [], None
    for line, at in zip(run["tests"], run["tests_at"]):
        m = re.match(r"T speed test way 1 \(.*\): from frame (\d+)", line)
        if m:
            start = (int(m.group(1)), at)
        elif line.startswith("T speed test"):   # a new test or a stop ends the way; another way's start does not
            if not re.match(r"T speed test way [23] ", line):
                start = None
        elif re.match(r"T way 1: \d+ frames", line) and start:
            out.append((start[0], run["intervals"][start[1]:at]))
            start = None
    return out


def calc_settings(run):
    """What the calculator ran: build, MHz, ns a bucket switch, JIT, 3D mode, sound. None: the log does not say."""
    build = header(run, r"^H game .*; build (\S+)\s*$") or re.search(r"run: build ([^,\s]+),", run["run"])
    speed = header(run, r"^H cpu speed: .*measured (\d+) MHz")
    machine = header(run, r"^H machine: .*; cpu (\d+) MHz; .*; switch (\d+) ns")
    mhz = int(speed.group(1)) if speed and int(speed.group(1)) else int(machine.group(1)) if machine else 0
    s = header(run, r"^H settings: .*, cpu (.*?), 3d (.*?), flags ")
    snd = header(run, r"^H sound: (mixing|silent mode|not mixed)")
    r3d = {"FAST": "fast", "EXACT": "exact", "FAST (NO ARENA: EXACT)": "exact", "ORACLE": "oracle"}
    return {
        "build": build.group(1) if build else None, "mhz": mhz or None,
        "switch_ns": int(machine.group(2)) if machine else None,
        "jit": s.group(1).startswith("FAST") if s else None, "r3d": r3d.get(s.group(2)) if s else None,
        "sound": {"mixing": "mixing", "silent mode": "silent", "not mixed": "not mixed"}[snd.group(1)] if snd else None,
    }


def mismatch(calc, model):
    """Why the calculator's run and the model's did not run the same thing, or None."""
    missing = [k for k, v in calc.items() if v is None]
    if missing:
        return "the log's header does not give: " + ", ".join(missing)
    if calc["build"] != model["build"]:
        return "the calculator ran build %s, the model run is build %s" % (calc["build"], model["build"])
    if abs(calc["mhz"] - model["mhz"]) > 0.02 * model["mhz"]:
        return "the calculator ran at %d MHz, the model's report is at %g MHz" % (calc["mhz"], model["mhz"])
    for key, what in (("jit", "CPU mode (jit=)"), ("r3d", "3D mode (r3d=)"), ("sound", "sound (audio=, spusilent=)")):
        if calc[key] != model[key]:
            return "the %s differs: calculator %s, model %s" % (what, calc[key], model[key])
    return None


def compare(run_dir, log):
    """One scene: (first frame, last frame, frames, model ms, calculator ms, the calculator's build), or Skip."""
    model = read_model(run_dir)
    lo, hi = model["first"], model["first"] + len(model["cycles"]) - 1
    if not os.path.exists(log):
        raise Skip("no log " + log)
    game = []
    for r in proflog.read_runs(log):
        m = header(r, r'^H game (.{4}) "(.*)" \(')
        if m and (m.group(1), m.group(2)) == model["rom"]:
            game.append(r)
    if not game:
        raise Skip("no run of %s \"%s\" (the model run's rom.nds) in %s" % (model["rom"] + (log,)))
    tests = [(r, first, ivs) for r in game for first, ivs in speed_tests(r)]
    if not tests:
        raise Skip("no speed test with a finished way 1 for %s in %s" % (model["rom"][0], log))
    # the newest test on the model's frames that ran the model's build and settings: an older matching test in the
    # same LOG is not hidden by a newer one of another build or other settings
    best, why = None, None
    for r, first, ivs in reversed(tests):
        inside = [iv for iv in ivs if lo <= iv["frame0"] and iv["frame0"] + iv["frames"] - 1 <= hi]
        if sum(iv["frames"] for iv in inside) < MIN_FRAMES:
            continue
        calc = calc_settings(r)
        differs = mismatch(calc, model)
        if differs is None:
            best = (calc, inside)
            break
        why = why or differs   # (the newest test's reason)
    if best is None:
        if why:
            raise Skip(why)
        r, first, ivs = tests[-1]
        end = ivs[-1]["frame0"] + ivs[-1]["frames"] - 1 if ivs else first
        raise Skip("the speed test timed frames %d-%d, the model %d-%d: fewer than %d frames in common (start the test "
                   "at the scene's bench save state)" % (first, end, lo, hi, MIN_FRAMES))
    calc, ivs = best
    a, b = ivs[0]["frame0"], max(iv["frame0"] + iv["frames"] - 1 for iv in ivs)
    held = [k for k in model["keys"] if k[1] > model["state"] and k[0] <= b]
    if held:
        raise Skip("the scene's key script presses keys in frames %d-%d, after its state (%s): the speed test "
                   "replays no input" % (min(k[0] for k in held), max(k[1] for k in held),
                                         "frame %d" % model["state"] if model["state"] >= 0 else
                                         "a boot, or a checkpoint whose frame is not known"))

    frames = sum(iv["frames"] for iv in ivs)
    cycles = sum(sum(model["cycles"][iv["frame0"] - lo:iv["frame0"] - lo + iv["frames"]]) for iv in ivs)
    ms = sum(sum(iv["ms"][x] for x in MODELLED) * iv["frames"] for iv in ivs)
    ms -= sum(iv["n"]["swch"] for iv in ivs) * calc["switch_ns"] / 1e6
    if ms <= 0:
        raise Skip("the log's buckets are empty in frames %d-%d" % (a, b))
    return a, b, frames, cycles / frames / (model["mhz"] * 1000.0), ms / frames, calc["build"]


def main(argv):
    runs, threshold, record, label, pairs = os.path.join(ROOT, "build/speed-arm/runs"), 10.0, \
        os.path.join(ROOT, "docs/DRIFT.md"), None, []
    i = 0
    while i < len(argv):
        a = argv[i]
        if a in ("--runs", "--threshold", "--record") and i + 1 < len(argv):
            v = argv[i + 1]
            i += 2
            if a == "--runs":
                runs = v
            elif a == "--threshold":
                threshold = float(v)
            else:
                record = v
            continue
        if a.startswith("-"):
            sys.exit(__doc__)
        if label is None:
            label = a
        elif "=" in a:
            pairs.append(a.split("=", 1))
        else:
            sys.exit(__doc__)
        i += 1
    if label is None or not pairs:
        sys.exit(__doc__)

    rows, bad, drift = [], False, False
    print("%-16s %-13s %10s %14s %8s" % ("scene", "frames", "model ms", "calculator ms", "error"))
    for scene, log in pairs:
        try:
            a, b, frames, m, c, build = compare(os.path.join(runs, label, scene), log)
        except Skip as why:
            print("%-16s no row: %s" % (scene, why))
            bad = True
            continue
        err = 100.0 * (m / c - 1.0)
        flag = abs(err) > threshold
        drift |= flag
        span = "%d-%d" % (a, b) + ("" if frames == b - a + 1 else " (%d)" % frames)
        print("%-16s %-13s %10.2f %14.2f %+7.1f%%%s" % (scene, span, m, c, err, "  DRIFT" if flag else ""))
        rows.append((build, scene, span, m, c, err))

    if record and rows:
        new = not os.path.exists(record) or os.path.getsize(record) == 0
        day = datetime.date.today().isoformat()
        with open(record, "a") as f:
            if new:
                f.write("# Model against calculator\n\nWritten by tools/calib/drift.py (issue #10): the same frames, "
                        "build and settings on both sides; build is the calculator's.\n\n" + HEADER)
            for build, scene, span, m, c, err in rows:
                f.write("| %s | %s | %s | %s | %s | %.2f | %.2f | %+.1f%% |\n"
                        % (day, build, label, scene, span, m, c, err))
    if drift:
        print("error beyond +-%g%%: recalibrate (tools/calc_speed/calibrate.py)" % threshold)
    if bad:
        print("some scenes gave no row (above)")
        return 1
    return 2 if drift else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
