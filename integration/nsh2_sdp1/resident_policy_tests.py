"""Included in both real resident gates. No live settings or network needed."""
import hashlib
import json
import subprocess
import time

from resident_idle import configure, location, status
from resident_smoke import Client
from witness import check, snapshot_rows


def exercise(root, exe, model):
    check(root.resolve() in location().resolve().parents)

    def observe():
        observed = json.loads(subprocess.check_output([exe, "--describe-idle"], timeout=5))
        check(observed == status())
        return observed

    check(observe()["source"] == "default")
    config = configure(["off", "1"])
    check(observe() == config and not config["enabled"])
    for bad in ("0", "01", "-1", "601", "1e2"):
        try:
            configure(["on", bad])
        except ValueError:
            continue
        raise AssertionError("invalid idle timeout accepted")
    check(observe() == config)
    location().write_bytes(b"nanshe.idle/1 0 9999999\n")
    check(observe()["source"] == "invalid" and status()["enabled"])
    configure(["off", "1"])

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
        check(observe()["seconds"] == 1)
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
