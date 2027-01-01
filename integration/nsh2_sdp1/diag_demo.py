"""Inspect actual CPU worker calls from a separate process, without private input in logs."""
import json
import struct
import subprocess
import sys
import tempfile
from pathlib import Path
from resident_smoke import Client, KEY, EXE, check, write
from accounting import Accounting


def query(c, turn=None):
    if turn is None:
        c.send("status")
        return c.next("status")
    c.send("diag", turn=turn)
    d = c.next("diag")["accounting"]
    check(d["contract"] == "nanshe.diag/1" and d["request"] == turn)
    check("opaque-input" not in json.dumps(d))
    print(json.dumps(d, separators=(",", ":")), flush=True)
    return d


def calls(d):
    return [r for op in d["operations"] for r in op["calls"]]


def verify(c, n, terminal):
    d = query(c, n)
    check(d["result"] == terminal["result"] and d["committed"] == terminal["committed"])
    rows = calls(d)
    check(d["tokens"]["total"] == sum(r["total"] for r in rows))
    if rows:
        prompt, sampled, accepted = struct.unpack_from("<III", bytes.fromhex(terminal["final_hex"]), 4)
        check((prompt, sampled, accepted) == tuple(rows[-1][k] for k in ("input", "sampled", "output")))
    return d


def demo(root):
    model = root / "tiny.gguf"
    write(model, "granite")
    store = root / "private"
    store.mkdir(mode=0o700)
    state = store / "extensions"
    state.mkdir(mode=0o700)
    (state / "extensions.txt").write_text("NSEXT1\nlocal_notes 1\nonline_research 1\n")
    flags = dict(local_notes=False, online_research=True, online=False, fallback=True)
    with Client(store, model) as c:
        ready = c.ready()
        check(ready["accounting"]["tokens"]["calls"] == 0)
        first, _ = c.finish(1, c.start(1, "opaque-input"), "completed")
        before = query(c)
        path = store / (KEY + ".sdp")
        saved = path.read_bytes()
        one = verify(c, 1, first)
        check(one["complete"] and one["tokens"]["output"] == 1 and one["tokens"]["input"] > 0)
        check(query(c, 1) == one)
        c.send("diag", turn=True)
        check(c.next("rejected")["reason"] == "unknown_turn")
        after = query(c)
        for field in ("pin", "remaining", "last", "accounting"):
            check(before[field] == after[field])
        check(saved == path.read_bytes())
        off, _ = c.finish(2, c.start(2, "latest news", settings=flags), "refused")
        check(verify(c, 2, off)["tokens"]["calls"] == 0)
        last = first
        if ready["capabilities"]["resident_research"] == "scripted":
            flags["online"] = True
            last, _ = c.finish(3, c.start(3, "What is the SDL release?", settings=flags), "completed")
            multi = verify(c, 3, last)
            a, b = calls(multi)
            check(a["superseded"] and not a["committed"] and b["committed"] and not c.previews)
            check(multi["tokens"]["output"] == 2 and multi["operations"][2]["tokens"]["total"] == 0)
            empty, _ = c.finish(4, c.start(4, "latest zorpflux release?", settings=flags), "refused")
            check(verify(c, 4, empty)["tokens"]["total"] == 0)
        retried = False
        for i in range(5, 8):
            last, _ = c.finish(i, c.start(i, "x"*900), "completed")
            d = verify(c, i, last)
            retried |= any(r["retried"] for r in calls(d))
        check(retried)
        st = query(c)["accounting"]
        print(json.dumps(st))
        check(st["tokens"] == st["by_model"][st["model"]] and st["resources"]["rss_bytes"])
        check(st["tokens"]["total"] == sum(t["tokens"]["total"] for t in st["by_turn"]))
        c.quit()
    with Client(store, model, last["pin"]) as c:
        fresh = c.ready()["accounting"]
        check(fresh["session"] != st["session"] and fresh["tokens"]["calls"] == 0)
        c.send("diag", turn=1)
        check(c.next("rejected")["reason"] == "unknown_turn")
        c.quit()
    for outcome, options in (("cancelled", dict(repeat=True)), ("failed", dict(invalid_output=True))):
        model = root / (outcome + ".gguf")
        write(model, "granite", **options)
        with Client(root / outcome, model) as c:
            c.ready()
            ids = c.start(1, "opaque-input")
            event, _ = c.finish(1, ids, outcome, cancel=outcome == "cancelled")
            d = verify(c, 1, event)
            check(not d["committed"] and d["tokens"]["sampled"] > 0)
            c.quit()
    model = root / "tiny.gguf"
    run = subprocess.run([sys.executable, "-B", Path(__file__).with_name("resident.py"), EXE,
                          root/"cli", KEY, "granite", model], input="status\none\ndiag 1\nstatus\n/quit\n",
                         text=True, capture_output=True, check=True, timeout=30)
    rows = [json.loads(line) for line in run.stdout.splitlines()]
    diag = [r for r in rows if r.get("contract") == "nanshe.diag/1"]
    check(len(diag) == 3 and diag[1]["tokens"] == diag[2]["tokens"])
    lost = Accounting(KEY, "test", "granite")
    lost.start(1)
    lost.event("2 answer")
    lost.finish("disconnected")
    check(not lost.status(False)["tokens"]["complete"])
    print("PASS resident accounting")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        demo(Path(tmp))
