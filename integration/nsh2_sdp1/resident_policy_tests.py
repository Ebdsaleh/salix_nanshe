"""Included in both real resident gates. No live settings or network needed."""
import hashlib
import json
import subprocess
import sys
from pathlib import Path
import time

from resident_idle import configure, location, status
from witness import check, snapshot_rows


def settings(root, exe):
    check(root.resolve() in location().resolve().parents)
    script = Path(__file__).with_name("resident_idle.py")

    def cli(*args, reject=False):
        p = subprocess.run([sys.executable, "-I", "-B", script, *args],
                           capture_output=True, timeout=10)
        if reject:
            check(p.returncode == 1 and b"idle setting refused" in p.stderr)
            return None
        check(p.returncode == 0)
        return json.loads(p.stdout)

    def expect(enabled, seconds, source):
        wanted = dict(contract="nanshe.idle/2", enabled=enabled, seconds=seconds, source=source)
        native = json.loads(subprocess.check_output([exe, "--describe-idle"], timeout=5))
        check(native == status() == cli("status") == wanted)
        return wanted

    spec = json.loads(script.with_name("ResidentIdle.json").read_text(encoding="utf-8"))
    fresh = expect(False, 3600, "default")
    check(cli() == spec["readback"]["example"] == fresh and not location().exists())
    check(spec["contract"] == fresh["contract"] and spec["default"] == dict(enabled=False, seconds=3600))
    check(spec["interval"] == dict(unit="seconds", minimum=1, maximum=86400, integer=True))
    check(spec["helper"]["script"].endswith("/" + script.name))
    check(cli(*spec["helper"]["read"]) == fresh)
    check(cli(*spec["helper"]["enable_default"]) == expect(True, 3600, "saved"))
    check(cli(*spec["helper"]["disable"]) == expect(False, 3600, "saved"))
    check(cli("on") == expect(True, 3600, "saved"))
    for seconds in (1, 60, 600, 601, 3600, 86400):
        check(cli("on", str(seconds)) == expect(True, seconds, "saved"))
    saved = location().read_bytes()
    for args in (("on","0"), ("on","01"), ("on","-1"), ("on","86401"),
                 ("off","1e2"), ("on","3600","extra"), ("yes",)):
        cli(*args, reject=True)
        check(location().read_bytes() == saved)
    for enabled, seconds in ((False,1), (True,60), (True,600), (False,600)):
        old = f"nanshe.idle/1 {int(enabled)} {seconds}\n".encode("ascii")
        location().write_bytes(old)
        expect(enabled, seconds, "legacy")
        check(location().read_bytes() == old)
    check(cli("on") == expect(True, 3600, "saved"))
    check(location().read_bytes() == b"nanshe.idle/2 1 3600\n")
    for raw in (b"", b"nanshe.idle/1 1 601\n", b"nanshe.idle/2 1 86401\n",
                b"nanshe.idle/3 1 60\n", b"nanshe.idle/2 0 3600\r\n", b"x" * 49,
                b"nansheXidle/2 1 3600\n", b"nanshe.idle/2 2 1\n"):
        location().write_bytes(raw)
        expect(False, 3600, "invalid")
        check(location().read_bytes() == raw)
    check(cli("off","1") == expect(False, 1, "saved"))
    check(cli("on") == expect(True, 3600, "saved"))
    print("PASS fresh OFF, opt-in 3600 s, process restart, legacy migration, boundaries and rejection")


def exercise(root, exe, model):
    from resident_smoke import Client
    settings(root, exe)
    config = configure(["off", "1"])
    key, other = "1"*32, "2"*32
    store = root / "idle-lifecycle"
    with Client(store, model, key=key) as client:
        ready = client.ready()
        check(ready["idle"] == config)
        time.sleep(1.5)
        # Simulate a view change after acceptance. The consumer stages the
        # originating delivery even while viewing a different conversation.
        ids = client.start(1, "original")
        visible = other
        while True:
            event = client.next("preview", "delivery")
            check(event["origin"] == key != visible and event["request"] == 1)
            if event["event"] == "delivery":
                break
        check(event["sha256"] == hashlib.sha256(event["text"].encode()).hexdigest())
        client.send("status")
        active = client.next("status")
        check(active["pid"] == client.pid and active["state"] == "delivery")
        receipt = dict(request=1, ticket=ids[0], correlation=ids[1], sha256=event["sha256"])
        client.send("receipt", **receipt, origin=visible)
        check(client.next("rejected")["reason"] == "receipt_mismatch")
        client.send("receipt", **receipt)
        final = client.next("terminal")
        check(final["committed"] and final["acknowledged"] and final["load_serial"] == "1")
        check(client.next("status")["pid"] == client.pid)
        check(not (store / (other+".sdp")).exists())
        time.sleep(1.25)
        second, _ = client.finish(2, client.start(2, "original again"), "completed")
        pin = second["pin"]
        check(len(snapshot_rows((store/(key+".sdp")).read_bytes(), key, False)) == 2)
        configure(["on"])
        client.send("status")
        check(client.next("status")["idle"]["seconds"] == 3600)
        configure(["on", "1"])
        retired = client.next("disconnected")
        check(retired["reason"] == "yielded" and retired["exit"] == 0 and retired["recoverable"])
        client.send("recover")
        check(client.ready()["idle"]["enabled"])
        configure(["off"])
        time.sleep(1.5)
        again, _ = client.finish(3, client.start(3, "resumed"), "completed")
        check(again["pin"] != pin and len(snapshot_rows((store/(key+".sdp")).read_bytes(), key, False)) == 3)
        client.quit()
    with Client(store, model, key=other) as client:
        check(client.ready()["idle"] == config)
        client.finish(1, client.start(1, "isolated"), "completed")
        client.quit()
    check(len(snapshot_rows((store/(other+".sdp")).read_bytes(), other, False)) == 1)
    check(hashlib.sha256((store/(key+".sdp")).read_bytes()).hexdigest() == again["pin"])
    print("PASS idle transitions, restart, same-load origin receipt, separate histories and explicit stop")
