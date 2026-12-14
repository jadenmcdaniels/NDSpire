"""Bind and audit the continuous Twinleaf ARM926 calibration run."""
import argparse
import os
from bisect import bisect_right
from collections import Counter
from hashlib import sha256
from itertools import accumulate
from pathlib import Path
import re
import subprocess
import sys
import wave

import walk
import walk_long

END = walk_long.END
OPEN = 19091
HZ = walk_long.HZ
SETTINGS = dict(arg.split("=") for arg in (
    f"args={walk_long.ROUTE} measure={OPEN} r3d=fast shown=top render=1 slices=1 jit=1 "
    "geomskip=1 spusilent=0 audio=1 out565=1 sram=2 rom=stream cache=2304 quiet=0"
).split())
if os.environ.get("BOOT_SNDHLE"):  # boot.sh: the audible SND HLE's key, given to both replays
    SETTINGS["sndhle"] = os.environ["BOOT_SNDHLE"]
DEVICE = {"lcd": "device", "devicehz": "396", "profclock": "2"}
FIXTURE_SHA256 = "92c1d375cd72dd9497b2f3405cfea5c70adbcc55dc782debd1fbea2ae66030de"
DIGEST = r"[0-9a-f]{64}"
PICTURE = rf"(\d+) 396 (\d+) 1 1 ([0-9a-f]{{8}}|-) ({DIGEST}|-)(?: (\d+))?"
PCM = rf"(\d+) (\d+) ({DIGEST})(?: (?:{DIGEST}|-))?"  # scratch traces also have a prefix digest
BEFORE_FIRST = 2**32 - 1


def require(condition, message):
    if not condition:
        raise ValueError(message)


def bind(elf):
    """Recognize the ARM device branch by its audio buffer and timed PCM counter."""
    nm = subprocess.check_output(["arm-none-eabi-nm", "-n", "-S", elf], text=True)
    symbols = {}
    names = {"fe_vblank", "audio_buf", "model_audio_frames", "present_model_sample",
             "present_model_wait", "prof_model_clock_hook", "timing_frame_mark", "sram_model_mark",
             "nds_core_audio_read", "arena_shim_heap", "jit_write_code"}
    for line in nm.splitlines():
        match = re.fullmatch(r"([0-9a-f]+) (?:([0-9a-f]+) )?\w (\w+)", line)
        if match and match[3] in names:
            require(match[3] not in symbols, f"unsupported ELF: duplicate {match[3]}")
            symbols[match[3]] = (int(match[1], 16), int(match[2] or "0", 16))
    require(symbols.keys() == names, f"unsupported ELF: missing {', '.join(sorted(names - symbols.keys()))}")
    buffer, size = symbols["audio_buf"]
    require(size == 8192 * 4 and buffer % 4 == 0, "unsupported ELF: unexpected PCM buffer")
    require(symbols["arena_shim_heap"][1] > 0, "unsupported ELF: JIT tracking heap has no size")

    dis = subprocess.check_output(["arm-none-eabi-objdump", "-d", "--disassemble=fe_vblank", elf], text=True)
    instructions = {
        int(m[1], 16): m[2].split("@", 1)[0].strip()
        for line in dis.splitlines()
        if (m := re.fullmatch(r"\s*([0-9a-f]+):\s+[0-9a-f]{8}\s+(.+)", line))
    }

    def literal(pc, opcode):
        match = re.fullmatch(rf"{opcode}\s+(\w+), \[pc, #(-?\d+)\]", instructions.get(pc, ""))
        if match:
            word = instructions.get(pc + 8 + int(match[2]), "").split()
            if len(word) == 2 and word[0] == ".word":
                return match[1], int(word[1], 16)
        return None, None

    returns = []
    for pc, instruction in instructions.items():
        if not re.fullmatch(r"bl\s+[0-9a-f]+ <nds_core_audio_read>", instruction):
            continue
        nearby_literals = [literal(pc + offset, "ldr") for offset in (-4, -8)]
        if ("r0", buffer) not in nearby_literals:
            continue
        # The device path alone conditionally adds r0 to model_audio_frames.
        for at in range(pc + 4, pc + 32, 4):
            ptr, addr = literal(at, "ldrcc")
            if addr != symbols["model_audio_frames"][0]:
                continue
            load = re.fullmatch(rf"ldrcc\s+(\w+), \[{ptr}\]", instructions.get(at + 4, ""))
            if load and re.fullmatch(rf"addcc\s+{load[1]}, (?:{load[1]}, r0|r0, {load[1]})",
                                     instructions.get(at + 8, "")) and re.fullmatch(
                    rf"strcc\s+{load[1]}, \[{ptr}\]", instructions.get(at + 12, "")):
                returns.append(pc + 4)
    require(len(returns) == 1 and returns[0] in instructions,
            "unsupported ELF: could not uniquely bind the device PCM drain in fe_vblank")
    print(f"pcmmark={returns[0]:x},pcmbuf={buffer:x}")


def frame_records(path, pattern, end=END, *, prefix=None):
    rows = []
    with path.open() as stream:
        for line in stream:
            if prefix and not line.startswith(prefix):
                continue
            match = re.fullmatch(pattern + "\n", line)
            require(match and int(match[1]) == len(rows),
                    f"{path.name}: expected ordered frame {len(rows)}, got {line.strip()!r}")
            rows.append(match.groups()[1:])
    require(len(rows) == end, f"{path.name}: got {len(rows)}/{end} frame records")
    return rows


def check_setup(run):
    clock = [line[10:] for line in (run / "args.txt").read_text().splitlines() if line.startswith("profclock=")]
    require(len(clock) == 1 and clock[0] in ("0", "1", "2"), "args.txt: profclock must be 0, 1 or 2")
    for name, settings in (("args.txt", {**SETTINGS, **DEVICE, "profclock": clock[0]}),
                           ("args_pc.txt", {**SETTINGS, "hash": "565"})):
        lines = (run / name).read_text().splitlines()
        wav = [line for line in lines if line.startswith("wav=")]
        if name == "args_pc.txt" and wav:
            require(len(wav) == 1, "duplicate PC WAV option")
            settings["measure"] = str(END)
        else:
            require(not wav, "unexpected ARM WAV option")
        compared = [line for line in lines if not line.startswith("out=") and line not in wav]
        require(sorted(compared) == sorted(f"{k}={v}" for k, v in settings.items()),
                f"{name}: unexpected replay configuration")
    require((run / "lcd-timings.txt").read_bytes() ==
            Path(__file__).with_name("stream_timings.txt").read_bytes(), "unexpected stream calibration")
    require(not (run / "boot.state").exists(), "unexpected checkpoint in continuous boot evidence")


def check_lcd(run, pc_log, end=END):
    lcd = frame_records(run / "model.out.pictures", PICTURE, end)
    pc = frame_records(pc_log, r"frame (\d+) top=([0-9a-f]{8}|-) bottom=-", end, prefix="frame ")
    stamps = {}
    for frame, (ticks, fnv, digest, cycles) in enumerate(lcd):
        require((fnv == "-") == (digest == "-"), f"inconsistent visible LCD digest at frame {frame}")
        stamps[frame] = int(ticks), int(cycles) if cycles is not None else None
    walk_long.present_report.lcd_clock(range(end), stamps, HZ)
    missing = [f for f, (_, fnv, _, _) in enumerate(lcd) if fnv == "-" or pc[f][0] == "-"]
    mismatches = [f for f, (_, fnv, _, _) in enumerate(lcd) if fnv != pc[f][0]]
    print(f"Whole-boot LCD marks={end}; missing delivery or PC picture={len(missing)} {missing[:12]}; "
          f"RGB565 mismatches={len(mismatches)} {mismatches[:12]}; "
          f"clock={'exact cycles' if lcd[0][3] is not None else '32768 Hz ticks'}")
    return [(fnv, digest) for _, fnv, digest, _ in lcd], missing, mismatches


def check_pcm(run, blocks, wav, timed, end=END, opening=OPEN):
    arm = [(int(n), digest) for n, digest in frame_records(run / "model.out.pcm", PCM, end)]
    with blocks.open() as stream:
        first = stream.readline()
    if re.fullmatch(r"\d+\n", first):  # scratch archives recorded counts in frame order
        counts = list(map(int, blocks.read_text().splitlines()))
    else:
        counts = [int(n) for (n,) in frame_records(blocks, r"(\d+) (\d+)", end)]
    require(len(counts) == end and all(0 < count <= 8192 for count in counts),
            "PC reference must record one nonempty stereo PCM block per frame")
    mismatches = []
    with wave.open(str(wav), "rb") as ref:
        require((ref.getnchannels(), ref.getsampwidth(), ref.getframerate()) == (2, 2, 32728),
                "unexpected PC PCM format")
        require(ref.getnframes() == sum(counts) and wav.stat().st_size == 44 + 4 * sum(counts),
                "unexpected PC WAV payload length")
        for frame, count in enumerate(counts):
            payload = ref.readframes(count)
            require(len(payload) == 4 * count, f"truncated PC WAV at frame {frame}")
            if arm[frame] != (count, sha256(payload).hexdigest()):
                mismatches.append(frame)
    total = sum(n for n, _ in arm)
    actual_timed = sum(n for n, _ in arm[opening + 1:])
    print(f"Whole-boot PCM agreement={end - len(mismatches)}/{end}; "
          f"mismatches={mismatches[:12]}; stereo samples={total}; "
          f"timed observer={actual_timed} frontend={timed}")
    return not mismatches and actual_timed == timed and timed > 0


def model_stale(run):
    with (run / "model.out").open() as stream:
        for line in stream:
            match = re.fullmatch(r"stale (\d+) .*\n", line)
            if match:
                return int(match[1])
            if line.startswith("pcs"):
                break
    raise ValueError("missing final model stale counter")


def check_stale(run, end=END):
    final = model_stale(run)
    misses = Counter()
    with (run / "model.out.misses").open() as stream:
        require(stream.readline() == "pc imiss dmiss stale\n", "unexpected miss report format")
        for line in stream:
            pc, _, _, stale = line.split()
            require(int(stale) >= 0, "negative stale miss count")
            if int(stale):
                misses[int(pc, 16)] += int(stale)
    pc_counts = {hex(pc): n for pc, n in misses.items()}
    print(f"Whole-boot model stale fetches={final}; PCs={pc_counts}")
    rows = frame_records(run / "model.out.stale", r"(\d+) (\d+)", end)
    intervals = Counter()
    by_pc = Counter()
    with (run / "model.out.stale-events").open() as stream:
        for line in stream:
            match = re.fullmatch(r"(\d+) ([0-9a-f]+)\n", line)
            require(match, "malformed stale-event row")
            frame, pc = int(match[1]), int(match[2], 16)
            require(frame == BEFORE_FIRST or frame < end, "stale event outside the LCD count")
            intervals[frame] += 1
            by_pc[pc] += 1
    require(final == sum(intervals.values()) and misses == by_pc, "stale event, miss and model totals disagree")
    previous = 0
    changes = []
    for frame, (count,) in enumerate(rows):
        count = int(count)
        start = BEFORE_FIRST if frame == 0 else frame - 1
        require(count - previous == intervals[start], f"stale event and counter disagree at frame {frame}")
        if count != previous:
            changes.append((frame, count - previous))
        previous = count
    require(previous + intervals[end - 1] == final, "stale counter disagrees after the final LCD mark")
    timed = sum(count for frame, count in changes if frame > OPEN)
    print(f"Stale LCD intervals={len(changes)}; first increments={changes[:12]}; "
          f"timed fetches={timed}; after last mark={intervals[end - 1]}")
    return final == 0


def min_rolling(cycles, allowance=0):
    marks = [at + round(i * allowance) for i, at in enumerate(accumulate(cycles, initial=0))]
    return min((bisect_right(marks, at + HZ) - i - 1
                for i, at in enumerate(marks) if at + HZ <= marks[-1]), default=None)


def report_walk(run, archive, pictures, missing, mismatches):
    require(not any(f >= OPEN for f in missing + mismatches), "timed LCD picture missing or mismatched")
    frontend = walk.frontend_allowance(walk.calculator_run(archive))
    print("\nCalibrated walking and standing (original timing intervals)")
    walk.report_reference(frontend)
    anchors = walk_long.ANCHORS | {f: walk.ANCHORS[f] for f in walk.LEGS[0]}
    rows = walk.replay(run, anchors, END - OPEN - 1, route=walk_long.ROUTE, opening=OPEN,
                       verified_pictures={f: fnv for f, (fnv, _) in enumerate(pictures)})
    require(all(r["drawn"] == 1 for r in rows), "timed buckets do not record every draw")
    total_cycles = sum(r["cycles"] for r in rows)
    print(f"Timed frames {OPEN + 1}–{END - 1}: {len(rows)} draws, "
          f"{total_cycles} cycles ({total_cycles / HZ:.6f} s)")
    for name, lo, hi in (("Shared short leg", 19092, 19155),
                         ("Sustained walk including turns", 19124, 20179),
                         ("Standing", 20212, END - 1)):
        print(name)
        cycles = walk_long.selected(rows, pictures, lo, hi, frontend)
        counts, (tail, completions) = walk_long.whole_seconds(cycles, HZ)
        print(f"Raw drawn completions per full modeled second={counts}; trailing {tail:.3f} s={completions}")
        raw, inclusive, _ = walk.model_timing(walk.select(rows, [(lo, hi)]), frontend)
        print(f"Minimum draws in a rolling modeled second: raw={min_rolling(cycles)}, "
              f"inclusive={min_rolling(cycles, (inclusive - raw) * HZ / 1000)}")
        if (lo, hi) == (walk_long.OPENING + 1, walk_long.WALK_END):
            status = "met" if 1000 / inclusive >= 60 else "below"
            print(f"Inclusive sustained mean is {status} the 60 fully drawn FPS target")


def audit(args):
    run = args.run
    check_setup(run)
    pics, missing, mismatches = check_lcd(run, args.pc_log or run / "pc_run.txt")
    failures = []
    if missing or mismatches:
        failures.append("LCD delivery or matching")
    timed = re.findall(r"^model audio frames=(\d+)$", (run / "run.txt").read_text(), re.M)
    require(len(timed) == 1, "missing or duplicate frontend PCM counter")

    def check(label, fn, *params):
        try:
            if fn(*params) is False:
                failures.append(label)
        except (OSError, EOFError, ValueError, IndexError, KeyError, wave.Error) as error:
            print(f"{label} evidence failed: {error}", file=sys.stderr)
            failures.append(label)

    check("PCM", check_pcm, run, args.blocks or run / "pc.blocks", args.wav or run / "pc.wav", int(timed[0]))
    check("stale fetches", check_stale, run)
    check("calibrated timing", report_walk, run, args.archive, pics, missing, mismatches)
    print("Continuous boot audit: " + ("FAIL (" + ", ".join(failures) + ")" if failures else "PASS"))
    return int(bool(failures))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("bind").add_argument("elf", type=Path)
    preflight = commands.add_parser("preflight")
    preflight.add_argument("fixture", type=Path)
    preflight.add_argument("archive", type=Path)
    replay = commands.add_parser("audit")
    replay.add_argument("run", type=Path)
    replay.add_argument("archive", type=Path)
    for name in ("pc-log", "blocks", "wav"):
        replay.add_argument(f"--{name}", type=Path, help="use an archived PC referee artifact")
    args = parser.parse_args()
    try:
        if args.command == "bind":
            bind(args.elf)
        elif args.command == "preflight":
            with args.fixture.open("rb") as fixture:
                require(sha256_file(fixture) == FIXTURE_SHA256, "unexpected Platinum NDZ fixture")
            walk.frontend_allowance(walk.calculator_run(args.archive))
        else:
            return audit(args)
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as error:
        parser.exit(2, f"{error}\n")
    return 0


def sha256_file(stream):
    digest = sha256()
    for block in iter(lambda: stream.read(1024 * 1024), b""):
        digest.update(block)
    return digest.hexdigest()


if __name__ == "__main__":
    sys.exit(main())
