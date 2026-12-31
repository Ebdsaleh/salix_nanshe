"""Run the real resident launcher, CPU decode, NSH2 cancellation and restart offline."""
import json
import os
from pathlib import Path
import queue
import threading
import signal
import subprocess
import sys
import tempfile
import time
from tiny_model import write
from witness import check, digest, snapshot_rows

EXE = Path(sys.argv[1]).resolve()
KEY = "a" * 32
CLI = Path(__file__).with_name("resident.py")


def bounded_read(stream, timeout, line=False):
    output = queue.Queue(1)

    def read():
        output.put(stream.readline() if line else os.read(stream.fileno(), 65536))

    threading.Thread(target=read, daemon=True).start()
    return output.get(timeout=timeout)


def run(store, model, prompts, pin="new", profile="granite", allowed=0):
    cmd = [sys.executable, "-B", CLI, EXE, store, KEY, profile, model, "--pin", pin, "--pool-mib", "96"]
    result = subprocess.run(cmd, input=prompts, text=True, capture_output=True, timeout=35)
    if result.returncode != allowed:
        raise RuntimeError(result.stdout[-1200:] + result.stderr[-500:])
    return [json.loads(line) for line in result.stdout.splitlines()]


def stream_stop(store, model):
    # Issue a real Ctrl+C after seeing live output, then let the next turn hit its cap.
    cmd = [sys.executable, "-B", CLI, EXE, store, KEY, "granite", model, "--tokens", "512",
           "--threads", "1"]
    child = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                             stderr=subprocess.DEVNULL, bufsize=0)
    try:
        # CTest may lack a Windows console. Use the operator's first-preview
        # Stop command there, preserving the same Cancel and CancelAck checks.
        scripted = os.name == "nt"
        child.stdin.write((b"/preview-stop " if scripted else b"") + b"stream\nagain\n/quit\n")
        end = time.monotonic() + 30
        pieces = [[], []]
        terminals = []
        pending = b""
        while len(terminals) < 2:
            left = end - time.monotonic()
            check(left > 0)
            data = bounded_read(child.stdout, left)
            check(data)
            lines = (pending + data).split(b"\n")
            pending = lines.pop()
            for line in lines:
                event = json.loads(line)
                if event["event"] == "preview":
                    pieces[len(terminals)].append(event["text"])
                    if not scripted and len(pieces[0]) == 1 and not terminals:
                        child.send_signal(signal.SIGINT)
                if event["event"] == "terminal":
                    terminals.append(event)
        check(child.wait(timeout=15) == 0)
        a, b = terminals
        check(a["outcome"] == 5 and a["cancel_acks"] and b["outcome"] == 2)
        check(len(pieces[1]) > 1 and b["text"].startswith("".join(pieces[1])))
        check(a["load_serial"] == b["load_serial"] == 1 and a["pin"] == b["pin"] == "new")
        check(not (store / (KEY + ".sdp")).exists())
        check(pieces[0])
        print("PASS", "first-preview Stop" if scripted else "Ctrl+C",
              "during streaming, CancelAck, next partial turn, no commit",
              [len(x) for x in pieces], "preview events", len(b["text"]), "terminal bytes")
    finally:
        child.stdin.close()
        child.stdout.close()
        child.wait(timeout=15)


def idle_handoff(root):
    model = root / "granite.gguf"
    cmd = [sys.executable, "-B", CLI, EXE, root / "idle", KEY, "granite", model, "--pool-mib", "96"]
    with subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.DEVNULL, text=True) as idle:
        check(json.loads(bounded_read(idle.stdout, 15, line=True))["event"] == "ready")
        competing = run(root / "successor", model, "take over\n/quit\n")
        check(competing[-1]["committed"])
        check(idle.wait(timeout=10) == 0)
        check(json.loads(idle.stdout.readline())["event"] == "yielded")
        print("PASS idle service yielded its 96 MiB budget to a waiting controller")


def main(root):
    for profile, arch in (("granite", "granite"), ("qwen4", "qwen2")):
        model, store = root / (profile + ".gguf"), root / profile
        write(model, arch)
        events = run(store, model, "first\n/cancel " + "x"*850 + "\nthird\n/quit\n", profile=profile)
        turns = [x for x in events if x["event"] == "terminal"]
        accepted = [x for x in events if x["event"] == "accepted"]
        check(len({x["correlation"] for x in accepted}) == 3)
        check([x["ticket"] for x in turns] == [1, 2, 3])
        check([x["outcome"] for x in turns] == [1, 5, 1] and turns[1]["cancel_acks"])
        check(all(x["load_serial"] == 1 and not x["unloads"] for x in turns))
        check(turns[0]["pin"] == turns[1]["pin"] != turns[2]["pin"])
        saved = store / (KEY + ".sdp")
        before = saved.read_bytes()
        check(digest(before).hex() == turns[2]["pin"] and len(snapshot_rows(before, KEY, False)) == 2)
        run(store, model, "stale\n", turns[0]["pin"], profile, 2)
        check(saved.read_bytes() == before)
        resume = run(store, model, "restart\n/quit\n", turns[2]["pin"], profile)
        check(resume[-1]["committed"] and len(snapshot_rows(saved.read_bytes(), KEY, False)) == 3)
        print("PASS", profile, "one load, tickets 1/2/3, Completed/Cancelled/Completed,",
              "stale pin refused, fresh process resumed 3 committed pairs")
    from longform_demo import regression
    regression(root)
    from capacity_demo import exercise as capacity
    capacity(root)
    from auto_completion import exercise as completion
    completion(root)
    from resident_policy_tests import exercise
    exercise(root, EXE, root / "granite.gguf")
    idle_handoff(root)  # preference remains off, queue pressure still yields
    repeat = root / "stream.gguf"
    write(repeat, "granite", repeat=True)
    stream_stop(root / "stream", repeat)
    state = json.loads(subprocess.check_output([EXE, "--describe-pool"], timeout=5))
    check(state["active"] == state["ram_reserved_bytes"] == 0)
    print("PASS retired", state)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="resident demo ") as directory:
        # Private profile for this process tree. Never write the operator's settings.
        os.environ["LOCALAPPDATA" if os.name == "nt" else "HOME"] = directory
        main(Path(directory))
