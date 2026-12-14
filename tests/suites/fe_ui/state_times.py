"""Check state timing in the frontend's failure/rewind script and in older logs."""
import contextlib
import io
from pathlib import Path
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools"))
import proflog


def report(run, lo=None, hi=None):
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        proflog.table(run, lo, hi, None)
    return out.getvalue()


def test_frontend(path):
    run, = proflog.read_runs(path)
    states = run["states"]
    assert len(states) == 4, states
    expected = [("save", 1, True), ("save", 2, False), ("load", 2, False), ("load", 1, True)]
    for state, (operation, slot, success) in zip(states, expected):
        assert (state["operation"], state["slot"], state["result"] == 0) == (operation, slot, success), state
        assert state["medium"] == "calc" and state["reason"] == (0 if success else 4 if operation == "save" else 100), state
        assert (state["stage_ms"] >= 0) == (operation == "load"), state
        assert state["claim_ms"] == -1, state
        assert (state["payload_ms"] >= 0) == (success or operation == "save"), state
        assert (state["commit_ms"] >= 0) == (success and operation == "save"), state
        assert (state["thumb_ms"] >= 0) == success, state
        assert state["wait_ms"] == 0 and state["defer_ms"] >= 0, state
        assert max(state["thumb_ms"], 0) <= state["extra_ms"], state
        assert state["context"] == "input" and state["interval"] is not None, state
        frame = state["frame"]
        filtered = report(run, frame, frame)
        assert state["line"] + " | frames " in filtered, filtered
        assert "input " in filtered
        assert state["line"] not in report(run, frame + 1, frame + 1)
    load = states[-1]
    iv = load["interval"]
    assert iv["frame0"] + iv["frames"] - 1 == load["frame"], iv
    index = run["intervals"].index(iv)
    assert run["intervals"][index + 1]["frame0"] < load["frame"], run["intervals"]


def test_archived_and_repeated_frames(directory):
    legacy = "D state save slot 1 result 0 io_ms 500 extra_ms 3"
    menu = "D state save slot 2 result 0 io_ms 25 extra_ms 3 frame 5 context menu wait_ms 50"
    repeated = "D state load slot 1 result -1 io_ms 123 extra_ms 0 frame 5 context input wait_ms 0"
    prefix = "I 2000 0 10 10 10 0 0 10.0 |" + " 0.00" * 13
    # The first interval has the old, shorter counter list. Both contain frame 5.
    old = prefix + " 1.25 0.00 0.00 |" + " 0" * 9 + " | 0 L1 0"
    new = prefix + " 15.50 0.00 0.00 |" + " 0" * 11 + " | 0 L1 0"
    with tempfile.NamedTemporaryFile(mode="w+", dir=directory) as log:
        log.write("\n".join(("==== run", "H game test", legacy, old, menu, repeated, new, "")))
        log.flush()
        run, = proflog.read_runs(log.name)
    assert len(run["intervals"]) == 2 and not run["bad"], run
    assert run["states"][0]["payload_ms"] is None
    assert run["states"][1]["wait_ms"] == 50
    assert proflog.parse_state(menu + " medium usb") is None
    assert legacy + " | frame unavailable" in report(run)
    selected = report(run, 5, 5)
    assert legacy not in selected
    assert menu + "\n" in selected
    assert repeated + " | frames 0-9 input 155.00 ms (15.50 ms/frame)" in selected, selected


if __name__ == "__main__":
    path = Path(sys.argv[1])
    test_frontend(path)
    test_archived_and_repeated_frames(path.parent)
