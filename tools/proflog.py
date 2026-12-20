#!/usr/bin/env python3
"""Reads the logger's file (nds4nspire_log.txt.tns, src/app/proflog.c) and prints, per game run, the ms per game frame
of every time bucket: the mean over the intervals (weighted by their frames) and the worst interval.

  tools/proflog.py LOG [--frames A-B] [--report REPORT.txt] [--check]

--frames A-B: only the intervals whose game frames lie inside A..B (the core's frame counter, column frame0; an
  interval that straddles A or B is taken when at least half of its frames are inside).
  State records use the frame that ran the operation. Older unframed records are shown only in the full report.
  State phase durations are inclusive of I/O at that phase, in whole milliseconds. -1 means the phase was skipped.
--report: a bench report (build/speed-arm/runs/LABEL/SCENE/report.txt): the model's "ms by the cache model" per
  subsystem beside our buckets (tools/speed/buckets.txt -> our buckets, MAP below), and the ratio calculator/model.
--check: I and D state lines parse, and interval buckets add up to their wall time
  within 2% and 1 ms (the wall is whole ms; when the interval has 1 ms or more per frame), exit status 1 on a failure.
  logger-off: a run whose header says "H profiling: buckets off" (the default game logger since logger-off: one clock
  read a frame, the bucket columns 0) has no bucket sum to check; its walls and the diagnostic lines still parse.
Diagnostic lines (the settings key proflog=1, logger-off part B): "D <topic> <key> <integer> ..." after an I line,
  topics usb pace pres pad chg held clock (DIAG_KEYS below); each goes to that interval's "diag"[topic] as a dict.
  The table prints their means per interval and per frame (diag_table).
"""
import re
import sys

BUCKETS = ["cpu", "evt", "vline", "2d", "3d", "geom", "spu", "dma", "cart", "romf", "ndz",
           "pres", "aud", "input", "pace", "menu"]
COUNTERS = ["swch", "tasks", "romrd", "rommis", "romkb", "ndzpg", "gxin", "usbrd", "usbms", "gskip", "grepl"]   # usbrd usbms: ROM reads from the USB drive, their ms; gskip grepl (geom2): 3D frames left unbuilt, replays

# Our buckets grouped against the model's subsystems (tools/speed/buckets.txt). Loose where marked:
#  cpu   <- interp jit9 jit7 stubs jitc io division libc other: the model's io holds every I/O handler (ours: cpu, but
#           GXFIFO writes are geom and the cartridge's ROM reads cart); libc's memcpy also serves 2D/3D/DMA; the
#           model's "sched" is Core:: and Gpu:: (Core::schedule runs inside the CPU's time in ours)
#  evt+vline <- sched: the scanline tasks without drawing and the other events (loose: see cpu)
#  3d    <- 3draster 3dpost
#  geom  <- geom gxfifo
#  rom   <- (none: the bench reads the ROM from RAM; ours cart+romf+ndz)
#  frontend <- frontend (the headless runner presents nothing: ours pres+aud+input have no model figure)
GROUPS = [
    ("cpu", ["cpu"], ["interp", "jit9", "jit7", "stubs", "jitc", "io", "division", "libc", "other"]),
    ("evt+vline", ["evt", "vline"], ["sched"]),
    ("2d", ["2d"], ["2d"]),
    ("3d", ["3d"], ["3draster", "3dpost"]),
    ("geom", ["geom"], ["geom", "gxfifo"]),
    ("spu", ["spu"], ["spu"]),
    ("dma", ["dma"], ["dma"]),
    ("rom", ["cart", "romf", "ndz"], []),
    ("frontend", ["pres", "aud", "input"], ["frontend"]),
    ("pace", ["pace"], []),
    ("menu", ["menu"], []),
]

DECIMAL = r"\d+(?:\.\d+)?"
I_RE = re.compile(r"^I\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+)\s+"
                  rf"({DECIMAL})\s+\|(.*)\|(.*)\|\s*(\d+)\s+(\S+)\s+(-?\d+)\s*$")
STATE_PHASES = ("claim_ms", "stage_ms", "payload_ms", "commit_ms", "thumb_ms")
MENU_RE = re.compile(r"M menu (\d+) ms after frame (\d+)")
STATE_RE = re.compile(
    r"D state (?P<operation>save|load) slot (?P<slot>\d+) result (?P<result>-?\d+)"
    r" io_ms (?P<io_ms>\d+) extra_ms (?P<extra_ms>\d+)"
    r"(?: frame (?P<frame>\d+) context (?P<context>input|menu|exit) wait_ms (?P<wait_ms>\d+)"
    r"(?: medium (?P<medium>calc|usb) reason (?P<reason>-?\d+) defer_ms (?P<defer_ms>\d+)"
    + "".join(fr" {name} (?P<{name}>-1|\d+)" for name in STATE_PHASES) + r")?)?\s*"
)


# logger-off part B: the diagnostic lines' topics and their keys, in order (src/app/proflog.c dg_lines)
DIAG_KEYS = {
    "usb": ("win", "served", "spin_us", "sleeps", "sleep_us", "comp", "stalls", "starve", "core", "res", "taken", "dev_ms",
            "ringmin", "rate"),
    "pace": ("poll_us", "snd_us", "hub_us", "hub_n", "wait_us"),
    "pres": ("hud_us", "hud_n", "rects_us", "drain_us", "flip_us", "turned", "same", "direct", "full", "fallback",
             "refused"),
    "pad": ("scan_us", "scans"),
    "chg": ("frames", "us", "min_us", "max_us"),
    "held": ("frames", "us", "min_us", "max_us"),
    "clock": ("mhz", "a7zone", "a7zone_size"),
}
BUCKETS_OFF = "H profiling: buckets off"


def parse_diag(line):
    """A diagnostic line -> (topic, {key: int}), None when it is not one (or does not parse)."""
    w = line.split()
    if len(w) < 2 or w[0] != "D" or w[1] not in DIAG_KEYS:
        return None
    keys = DIAG_KEYS[w[1]]
    pairs = w[2:]
    if len(pairs) != 2 * len(keys) or tuple(pairs[0::2]) != keys:
        return None
    if not all(re.fullmatch(r"-?\d+", v) for v in pairs[1::2]):
        return None
    return w[1], dict(zip(keys, map(int, pairs[1::2])))


def parse_state(line):
    match = STATE_RE.fullmatch(line)
    if not match:
        return None
    fields = match.groupdict()
    for name in ("slot", "result", "io_ms", "extra_ms", "frame", "wait_ms", "reason", "defer_ms", *STATE_PHASES):
        if fields[name] is not None:
            fields[name] = int(fields[name])
    return dict(fields, line=line, interval=None)


def parse_i(line):
    m = I_RE.match(line)
    if not m:
        return None
    b = m.group(9).split()
    c = m.group(10).split()
    if len(b) != len(BUCKETS) or len(c) not in (len(COUNTERS), len(COUNTERS) - 2):   # (logs before geom2: no gskip grepl)
        return None
    frames, drawn = int(m.group(3)), int(m.group(4))
    if (not all(re.fullmatch(DECIMAL, value) for value in b)
            or not all(value.isdecimal() for value in c) or frames == 0 or drawn > frames):
        return None
    return {
        "wall": int(m.group(1)), "frame0": int(m.group(2)), "frames": frames, "drawn": drawn,
        "top": int(m.group(5)), "bottom": int(m.group(6)), "r3d": int(m.group(7)), "speed": float(m.group(8)),
        "ms": dict(zip(BUCKETS, map(float, b))), "n": dict(zip(COUNTERS, map(int, c))),
        "skip": int(m.group(11)), "layout": m.group(12), "sound": int(m.group(13)),
    }


def read_runs(path):
    """Read game runs and link input-path state records to the interval that follows them."""
    runs, cur, run_line = [], None, ""
    pending_states = []
    with open(path, "r", errors="replace") as f:
        for raw in f:
            line = raw.rstrip("\n")
            if line.startswith("===="):
                run_line = line
                cur = None
                pending_states.clear()
                continue
            kind = line[:1]
            if kind == "H" and line.startswith("H game "):
                cur = {"run": run_line, "header": [], "intervals": [], "states": [], "menus": [],
                       "summary": [], "tests": [], "tests_at": [], "bad": [], "buckets_off": False}
                runs.append(cur)
                pending_states.clear()
            if cur is None:
                continue
            if kind == "H" or kind == "C":
                cur["header"].append(line)
                if line.startswith(BUCKETS_OFF):
                    cur["buckets_off"] = True
            elif kind == "I":
                iv = parse_i(line)
                (cur["intervals"].append(iv) if iv else cur["bad"].append(line))
                # The next interval contains the input that produced these records.
                # A rewind can reuse the same frame numbers in a different interval.
                for state in pending_states:
                    if iv and iv["frame0"] <= state["frame"] < iv["frame0"] + iv["frames"]:
                        state["interval"] = iv
                pending_states.clear()
            elif line.startswith("M menu"):
                menu = MENU_RE.fullmatch(line)
                if menu:
                    cur["menus"].append(dict(ms=int(menu[1]), frame=int(menu[2])))
                else:
                    cur["bad"].append(line)
            elif kind == "D" and line[2:].split(" ", 1)[0] in DIAG_KEYS:
                d = parse_diag(line)
                last = cur["intervals"][-1] if cur["intervals"] else None
                if d is None or last is None or d[0] in last.setdefault("diag", {}):
                    cur["bad"].append(line)
                else:
                    last["diag"][d[0]] = d[1]
            elif line.startswith("D state "):
                state = parse_state(line)
                if state is None:
                    cur["bad"].append(line)
                else:
                    cur["states"].append(state)
                    if state["context"] == "input":
                        pending_states.append(state)
            elif kind in ("S", "D"):
                cur["summary"].append(line)
            elif kind == "T":
                cur["tests"].append(line)
                cur["tests_at"].append(len(cur["intervals"]))   # (tools/calib/drift.py: a way's intervals lie between its T lines)
    return runs


def read_report(path):
    model, head = {}, ""
    with open(path) as f:
        for line in f:
            if not head:
                head = line.strip()
            m = re.match(r"^\s{2}(\S+)\s+\d+\s+[\d.]+%\s+[\d.]+ ms\s+([\d.]+) ms\s*$", line)
            if m:
                model[m.group(1)] = float(m.group(2))
    return model, head


def inside(iv, lo, hi):
    if lo is None:
        return True
    a, b = iv["frame0"], iv["frame0"] + iv["frames"] - 1
    n = max(0, min(b, hi) - max(a, lo) + 1)
    return n * 2 >= iv["frames"]


def table(run, lo, hi, model):
    ivs = [iv for iv in run["intervals"] if inside(iv, lo, hi)]
    for h in run["header"]:
        if not h.startswith("C "):
            print("  " + h)
    if not ivs:
        print("  (no interval in that frame range)")
        print_states(run["states"], lo, hi)
        return
    frames = sum(iv["frames"] for iv in ivs)
    wall = sum(iv["wall"] for iv in ivs)
    mean = {b: sum(iv["ms"][b] * iv["frames"] for iv in ivs) / frames for b in BUCKETS}
    worst = {b: max(iv["ms"][b] for iv in ivs) for b in BUCKETS}
    total = sum(mean.values())
    f0, f1 = ivs[0]["frame0"], ivs[-1]["frame0"] + ivs[-1]["frames"] - 1
    print(f"  intervals {len(ivs)}, game frames {f0}-{f1} ({frames} counted), wall {wall} ms, "
          f"{total:.2f} ms per game frame = {100 * 16.715 / total if total else 0:.1f}% speed, drawn {sum(iv['drawn'] for iv in ivs)}")
    print(f"  {'bucket':10} {'mean ms/f':>10} {'worst':>9} {'share':>7}")
    for b in BUCKETS:
        print(f"  {b:10} {mean[b]:10.2f} {worst[b]:9.2f} {100 * mean[b] / total if total else 0:6.1f}%")
    print(f"  {'sum':10} {total:10.2f}")
    if model is not None:
        print(f"  {'group':10} {'calc ms/f':>10} {'model ms':>9} {'ratio':>7}  model subsystems")
        for name, ours, theirs in GROUPS:
            c = sum(mean[b] for b in ours)
            m = sum(model.get(t, 0.0) for t in theirs)
            r = f"{c / m:7.2f}" if m > 0 else "      -"
            print(f"  {name:10} {c:10.2f} {m:9.2f} {r}  {'+'.join(theirs) if theirs else '(none)'}")
        mt = sum(model.values())
        print(f"  {'all':10} {total:10.2f} {mt:9.2f} {total / mt if mt else 0:7.2f}")
    print_states(run["states"], lo, hi)
    diag_table(ivs)
    for s in run["summary"] + run["tests"]:
        print("  " + s)


def diag_sums(ivs):
    """The diagnostic lines of these intervals summed by topic and key (ringmin: the lowest seen, -1 none; rate,
    mhz, a7zone, a7zone_size: the last; min_us / max_us: the extremes over intervals with frames)."""
    out = {}
    for iv in ivs:
        for topic, d in iv.get("diag", {}).items():
            t = out.setdefault(topic, {})
            for k, v in d.items():
                if k == "ringmin":
                    if v >= 0:
                        t[k] = v if t.get(k, -1) < 0 else min(t[k], v)
                    else:
                        t.setdefault(k, -1)
                elif k in ("rate", "mhz", "a7zone", "a7zone_size"):
                    t[k] = v
                elif k == "min_us":
                    if d["frames"]:
                        t[k] = v if k not in t else min(t[k], v)
                elif k == "max_us":
                    t[k] = max(t.get(k, 0), v)
                else:
                    t[k] = t.get(k, 0) + v
    return out


def diag_table(ivs):
    with_diag = [iv for iv in ivs if iv.get("diag")]
    if not with_diag:
        return
    frames = sum(iv["frames"] for iv in with_diag)
    sums = diag_sums(with_diag)
    print(f"  diagnostics over {len(with_diag)} intervals, {frames} game frames (per frame: _us keys as ms)")
    for topic in DIAG_KEYS:
        if topic not in sums:
            continue
        t = sums[topic]
        cells = []
        for k in DIAG_KEYS[topic]:
            v = t.get(k, 0)
            if k.endswith("_us") and k not in ("min_us", "max_us"):
                cells.append(f"{k[:-3]} {v / 1000 / frames:.3f} ms/f")
            elif k == "us":
                cells.append(f"total {v / 1000:.1f} ms")
            elif k in ("min_us", "max_us"):
                cells.append(f"{k[:-3]} {v / 1000:.1f} ms")
            else:
                cells.append(f"{k} {v}")
        if topic in ("chg", "held") and t.get("frames"):
            cells.append(f"mean {t['us'] / 1000 / t['frames']:.1f} ms")
        print(f"  {topic:6} " + ", ".join(cells))


def print_states(states, lo, hi):
    for state in states:
        frame = state["frame"]
        if lo is not None and (frame is None or not lo <= frame <= hi):
            continue
        suffix = ""
        if frame is None:
            suffix = " | frame unavailable"
        elif state["context"] == "input":
            iv = state["interval"]
            if iv is None:
                suffix = " | input interval unavailable"
            else:
                first, n = iv["frame0"], iv["frames"]
                avg = iv["ms"]["input"]
                suffix = f" | frames {first}-{first + n - 1} input {avg * n:.2f} ms ({avg:.2f} ms/frame)"
        print("  " + state["line"] + suffix)


def check(runs):
    bad = 0
    for r in runs:
        bad += len(r["bad"])
        for line in r["bad"]:
            print("unparsed: " + line)
        for iv in r["intervals"] if not r.get("buckets_off") else []:   # (logger-off: no buckets to add up)
            s = sum(iv["ms"].values()) * iv["frames"]
            if iv["wall"] >= iv["frames"] and iv["wall"] >= 20 and abs(s - iv["wall"]) > 0.02 * iv["wall"] + 0.01 * iv["frames"] + 1.0:   # (+1: the wall is whole ms, cut)
                print(f"sum {s:.1f} ms != wall {iv['wall']} ms: frame0 {iv['frame0']}")
                bad += 1
    return bad


def main(argv):
    args = argv[1:]
    if not args or args[0].startswith("-"):
        print(__doc__)
        return 2
    path, lo, hi, report, do_check = args[0], None, None, None, False
    i = 1
    while i < len(args):
        if args[i] == "--frames":
            lo, hi = (int(x) for x in args[i + 1].split("-"))
            i += 2
        elif args[i] == "--report":
            report = args[i + 1]
            i += 2
        elif args[i] == "--check":
            do_check = True
            i += 1
        else:
            print("unknown argument " + args[i])
            return 2
    runs = read_runs(path)
    model = None
    if report:
        model, head = read_report(report)
        print(f"model: {report}: {head}")
    if do_check:
        bad = check(runs)
        print(f"{len(runs)} runs, {sum(len(r['intervals']) for r in runs)} intervals, {bad} failures")
        return 1 if bad or not runs else 0
    for k, r in enumerate(runs):
        print(f"run {k + 1}: {r['run']}")
        table(r, lo, hi, model)
        print()
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
