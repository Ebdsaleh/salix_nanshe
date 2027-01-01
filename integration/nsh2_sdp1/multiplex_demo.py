"""Separate JSONL client, single-slot governor, two synthetic CPU GGUFs."""
import json
import tempfile
from pathlib import Path
from resident_smoke import Client, KEY, check, write, snapshot_rows


def demo(root):
    a, b = root / "answer.gguf", root / "analysis.gguf"
    write(a, "granite")
    write(b, "qwen2")
    def spec(mid, role, profile, path, **extra):
        row = dict(id=mid, path=str(path), roles=[role], profile=profile,
                   backend="cpu", enabled=True, min_ram_mib=64, threads=1)
        row.update(extra)
        return row
    config = root / "models.json"
    config.write_text(json.dumps(dict(contract="nanshe.models/1", pool_mib=96,
        roles={"answer":"local-a", "analysis":"local-b"}, routes={"list":"analysis"}, models=[
        spec("local-a", "answer", "granite", a), spec("local-b", "analysis", "qwen4", b),
        spec("missing", "analysis", "qwen4", root/"missing.gguf"),
        spec("disabled", "analysis", "qwen4", b, enabled=False),
        spec("oversize", "analysis", "qwen4", b, min_ram_mib=128),
        spec("gpu", "analysis", "qwen4", b, backend="cuda"),
        spec("wrong", "analysis", "granite", b)])))
    store = root / "private"
    store.mkdir(mode=0o700)
    ext = store / "extensions"
    ext.mkdir(mode=0o700)
    (ext / "extensions.txt").write_text("NSEXT1\nlocal_notes 1\nonline_research 0\n")
    (ext / "notes.txt").write_text("NSNOTE1\nNOTE 0 model scheduling\n")
    path = store / (KEY + ".sdp")
    options = ("--catalog", config)
    with Client(store, a, extra=options) as c:
        start = c.ready()
        check(start["catalog"]["resident"] == "local-a" and str(root) not in json.dumps(start))
        def run(n, role, model, switch=False):
            if n == 4:
                c.send("submit", request=n, text="list my notes", settings=dict(
                    local_notes=True, online_research=False, online=False, fallback=False))
            else:
                c.send("submit", request=n, selection={"role": role}, text="message " + str(n))
            if switch:
                loading = c.next("loading")
                check(loading["model"] == model and loading["catalog"]["resident"] is None)
                check(c.next("loaded")["model"] == model)
                c.pid = loading["pid"]
            cid = c.next("negotiated")["correlation"]
            ticket = c.next("accepted")["ticket"]
            done, _ = c.finish(n, (ticket, cid), "completed")
            c.send("diag", turn=n)
            d = c.next("diag")["accounting"]
            check(d["model"] == model and d["role"] == role and d["committed"])
            if n == 4:
                check(d["plan"] == "list" and "model scheduling" in done["text"])
            check(d["tokens"]["output"] > 0 and d["tokens"]["input"] > 0)
            check(all(r["model"] == model for op in d["operations"] for r in op["calls"]))
            c.send("status")
            status = c.next("status")
            check(status["catalog"]["resident"] == model)
            memory = status["accounting"]["resources"]
            check(memory["rss_bytes"] and memory["sampled_at"] == n)
            print("resource", model, memory)
            print("turn", n, model, d["profile"], d["admission"], d["generation"], d["tokens"])
            return done
        run(1, "answer", "local-a")
        prior = run(2, "answer", "local-a")
        saved = path.read_bytes()
        for mid, reason in (("missing","model_unavailable"), ("disabled","model_disabled"),
                            ("gpu","backend_unavailable"), ("oversize","ram_reservation"),
                            ("local-a","incompatible_model"), ("fake","unknown_model")):
            c.send("submit", request=3, text="deny", selection={"role":"analysis", "model":mid})
            check(c.next("rejected")["reason"] == reason)
            print("refused", mid, reason)
        c.send("submit", request=3, text="list my notes",
               settings=dict(local_notes=False, online_research=False, online=False, fallback=False))
        check(c.next("rejected")["reason"] == "operation_disabled")
        c.send("status")
        unchanged = c.next("status")
        check(unchanged["pid"] == start["pid"] and unchanged["catalog"]["attempts"] == 1)
        c.send("submit", request=3, text="cancel transition", selection={"role":"analysis"})
        event = c.next("loading")
        c.send("cancel", request=3, ticket=event["ticket"])
        c.next("stop_requested")
        stop = c.next("transition_cancelled")
        check(stop["exit"] in (0,54))
        check(not stop["committed"] and stop["pin"] == prior["pin"] and saved == path.read_bytes())
        print("transition cancelled", stop["exit"], stop["catalog"]["resident"])
        run(4, "analysis", "local-b", True)
        prior = run(5, "analysis", "local-b")
        saved = path.read_bytes()
        c.send("submit", request=6, text="wrong metadata", selection={"role":"analysis","model":"wrong"})
        c.next("loading")
        failed = c.next("transition_failed")
        check(failed["reason"] == "profile_mismatch" and failed["pin"] == prior["pin"])
        check(saved == path.read_bytes())
        print("rejected by engine", failed["reason"])
        last = run(7, "answer", "local-a", True)
        rows = snapshot_rows(path.read_bytes(), KEY, False)
        check([r[3] for r in rows] == [b"message 2",b"list my notes",b"message 5",b"message 7"])
        c.send("diag", turn=4)
        check(c.next("diag")["accounting"]["profile"] == "qwen4")
        c.send("status")
        status = c.next("status")
        print(json.dumps(status))
        t = status["accounting"]
        check(t["tokens"]["calls"] == 5 and t["resources"]["rss_bytes"])
        check(t["by_model"]["local-a"]["calls"] == 3 and t["by_model"]["local-b"]["calls"] == 2)
        check(t["tokens"]["total"] == sum(v["total"] for v in t["by_model"].values()))
        c.send("close")
        check(c.next("disconnected")["exit"] == 0)
        final = c.next("closed")["catalog"]
        check(all(m["loads"] == m["retirements"] for m in final["models"]))
        print("retired", [(m["id"],m["loads"],m["retirements"]) for m in final["models"]])
    with Client(store, a, last["pin"], extra=options) as c:
        check(c.ready()["accounting"]["tokens"]["calls"] == 0)
        c.quit()
    print("PASS multiplex")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="model roles ") as tmp:
        demo(Path(tmp))
