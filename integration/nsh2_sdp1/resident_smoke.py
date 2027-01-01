"""Independent client process for the private resident-client/1 bridge."""
import hashlib
import json
import os
from pathlib import Path
import queue
import signal
import subprocess
import sys
import tempfile
import threading

from tiny_model import write
from witness import check, digest, snapshot_rows

EXE = Path(sys.argv[1]).resolve()
KEY = "f" * 32


class Client:
    def __init__(self, root, model, pin="new", profile="granite", extra=(), key=KEY):
        self.origin = key
        self.events = queue.Queue(128)
        self.expected_exit = 0
        self.seq = 0
        self.session = None
        self.proc = subprocess.Popen([
            sys.executable, "-B", Path(__file__).with_name("resident_client.py"), EXE,
            root, key, profile, model, "--threads", "1", *([] if "--tokens" in extra else ["--tokens", "512"]), "--pin", pin, *extra
        ], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)

        def read():
            for line in self.proc.stdout:
                self.events.put(line)
            self.events.put(None)

        threading.Thread(target=read, daemon=True).start()

    def __enter__(self):
        return self

    def __exit__(self, exc, *_):
        self.proc.stdin.close()
        self.proc.wait(timeout=15)
        self.proc.stdout.close()
        if exc is None:
            check(self.proc.returncode == self.expected_exit)

    def send(self, op, **kw):
        kw.setdefault("session", self.session)
        self.proc.stdin.write(json.dumps(dict(op=op, **kw)).encode() + b"\n")
        self.proc.stdin.flush()

    def next(self, *events):
        raw = self.events.get(timeout=getattr(self, "event_timeout", 15))
        check(raw and len(raw) <= 524288)
        e = json.loads(raw)
        self.seq += 1
        check(e["contract"] == "nanshe.resident-client/1" and e["seq"] == self.seq)
        if e["event"] == "connecting":
            check(e["session"] != self.session)
            self.session = e["session"]
        check(e["session"] == self.session and e["origin"] == self.origin)
        if e["event"] not in events:
            raise AssertionError((events, e["event"], e.get("reason"), e.get("exit")))
        return e

    def ready(self, backend="cpu"):
        self.next("connecting")
        e = self.next("ready")
        c = e["capabilities"]
        check(e["pid"] > 0 and e["remaining"] == 16 and c["backend"] == backend
              and c["mask"] == 48 and c["preview"] == "SDP1" and not c["online"])
        self.pid = e["pid"]
        return e

    def start(self, n, prompt, **options):
        self.send("submit", request=n, text=prompt, **options)
        info = self.next("negotiated")
        e = self.next("accepted")
        check(e["request"] == n and e["correlation"] == info["correlation"] and int(e["ticket"]) > 0)
        return e["ticket"], e["correlation"]

    def finish(self, n, ids, expected, cancel=False, last_channel=False):
        self.research = []
        previews = []
        rejected = []
        requested = False
        while True:
            e = self.next("research", "preview", "delivery", "terminal", "settling", "rejected", "stop_requested")
            check(e["request"] == n and (e["ticket"], e["correlation"]) == ids)
            if e["event"] == "research":
                self.research.append(e["status"])
            elif e["event"] == "preview":
                check(e["provisional"] and e["text"])
                previews.append(e["text"])
                if len(previews) == 1 and cancel:
                    self.send("cancel", request=n, ticket=ids[0])
            elif e["event"] == "delivery":
                check(expected == "completed" and e["text"].startswith("".join(previews)))
                sha = hashlib.sha256(e["text"].encode()).hexdigest()
                check(sha == e["sha256"])
                self.send("receipt", request=n, ticket=ids[0], correlation=ids[1], sha256=sha)
            elif e["event"] == "stop_requested":
                check(expected == "cancelled" and not requested)
                requested = True
            elif e["event"] == "rejected":
                rejected.append(e["reason"])
            elif e["event"] == "terminal":
                break
        check(e["result"] == expected and e["committed"] == (expected == "completed"))
        final = bytes.fromhex(e["final_hex"])
        check(len(final) == 80 and final[0] == e["outcome"] and final[1] == e["stop"])
        check(final[48:] == digest(e["text"].encode()) and e["settled"] and e["acknowledged"])
        check(e["ack_sequence"] == 1 + e["cancel_sent"])
        check(e["load_serial"] == "1" and e["unloads"] == 0)
        if expected == "cancelled":
            check(requested)
        if expected == "failed":
            check(not previews)
        if expected in ("completed", "partial"):
            check(e["text"].startswith("".join(previews)))
        if cancel:
            check(requested and e["cancel_acks"] and previews)
        if last_channel:
            status = self.next("disconnected")
            check(status["reason"] == "session_limit" and status["exit"] == 0 and
                  status["recoverable"] and not status["uncertain"] and status["pin"] == e["pin"])
        else:
            status = self.next("status")
            check(status["pid"] == self.pid and status["state"] == "ready" and status["pin"] == e["pin"])
        print("request", n, expected, "ticket", ids[0], "previews", len(previews),
              "prefix", repr("".join(previews)[:8]),
              "bytes", len(e["text"].encode()), "CancelAck", e["cancel_acks"],
              "load", e["load_serial"], "unloads", e["unloads"], flush=True)
        self.previews = previews
        return e, rejected

    def quit(self):
        self.send("close")
        check(self.next("disconnected")["exit"] == 0)
        self.next("closed")


def main(root):
    model = root / "fixture.gguf"
    store = root / "conversation"
    write(model, "granite")
    with Client(store, model) as c:
        c.ready()
        c.send("status")
        check(c.next("status")["state"] == "ready")
        c.send("submit", request=1, text="x"*4083)
        check(c.next("rejected")["reason"] == "prompt")
        c.send("submit", request=1, text="<|im_start|>")
        check(c.next("rejected")["reason"] == "prompt")
        first, _ = c.finish(1, c.start(1, "one"), "completed")
        c.send("submit", request=1, text="duplicate")
        check(c.next("rejected")["reason"] == "replayed_request")
        c.send("cancel", request=1, ticket="1")
        check(c.next("rejected")["reason"] == "not_active")
        stop_ids = c.start(2, "x" * 850)
        c.send("cancel", request=2, ticket=stop_ids[0])
        stopped, _ = c.finish(2, stop_ids, "cancelled")
        check(stopped["cancel_acks"] and stopped["pin"] == first["pin"])
        second, _ = c.finish(3, c.start(3, "two"), "completed")
        c.send("submit", request=4, text="/quit")
        cid = c.next("negotiated")["correlation"]
        refused, _ = c.finish(4, (None, cid), "refused")
        check(refused["pin"] == second["pin"])
        check(first["pin"] != second["pin"])
        c.quit()
    with Client(store, model, second["pin"]) as c:
        check(c.ready()["pin"] == second["pin"])
        third, _ = c.finish(3, c.start(3, "three"), "completed")
        saved = (store / (KEY + ".sdp")).read_bytes()
        check(digest(saved).hex() == third["pin"] and len(snapshot_rows(saved, KEY, False)) == 3)
        c.quit()
    print("PASS restart with three verified pairs, replay, stale Stop and size refusal")
    with Client(store, model, third["pin"]) as c:
        c.ready()
        ticket, cid = c.start(4, "no receipt")
        while c.next("preview", "delivery")["event"] != "delivery":
            pass
        c.send("receipt", request=4, ticket=ticket, correlation=cid, sha256="0"*64)
        check(c.next("rejected")["reason"] == "receipt_mismatch")
        c.send("close")
        e = c.next("disconnected")
        check(e["reason"] == "receipt_missing" and e["pin"] == third["pin"])
        if os.name == "nt" and not e["recoverable"]:
            # A nonzero child exit can leave the Windows launcher quarantined.
            check(e["state"] == "held" and e["exit"] is None)
            c.expected_exit = 2
        c.next("closed")
    check((store / (KEY + ".sdp")).read_bytes() == saved)
    print("PASS bad receipt and close before Ack preserved prior bytes")
    invalid = root / "non-text.gguf"
    write(invalid, "granite", invalid_output=True)
    with Client(root / "invalid", invalid) as c:
        c.ready()
        failed, _ = c.finish(1, c.start(1, "bad output"), "failed")
        check(failed["stop"] == 11 and not failed["text"] and failed["pin"] == "new")
        check(not (root / "invalid" / (KEY + ".sdp")).exists())
        c.quit()
    print("PASS invalid model output failed without history publication")
    model = root / "stream.gguf"
    write(model, "granite", repeat=True)
    with Client(root / "stream", model) as c:
        c.ready()
        ids = c.start(1, "stream")
        c.send("cancel", request=1, ticket="999")
        c.send("submit", request=2, text="busy")
        cancelled, rejects = c.finish(1, ids, "cancelled", True)
        check(rejects == ["not_active", "busy"])
        partial, _ = c.finish(2, c.start(2, "after stop"), "partial")
        check(partial["pin"] == cancelled["pin"] == "new" and len(partial["text"]) == 256)
        check(not (root / "stream" / (KEY + ".sdp")).exists())
        if sys.platform == "linux":
            # The only target is the disposable child created by this fixture.
            previous, pid = c.session, c.pid
            fd = os.pidfd_open(pid)
            try:
                c.start(3, "disconnect")
                c.next("preview")
                signal.pidfd_send_signal(fd, signal.SIGKILL)
            finally:
                os.close(fd)
            while True:
                e = c.next("preview", "disconnected")
                if e["event"] == "disconnected":
                    break
            check(e["request"] == 3 and e["exit"] == -9 and e["recoverable"] and not e["uncertain"])
            c.send("recover")
            check(c.ready()["pid"] != pid)
            c.send("cancel", session=previous, request=4, ticket="1")
            check(c.next("rejected")["reason"] == "session")
            c.finish(4, c.start(4, "after recovery"), "partial")
            print("PASS active disconnect, no invented terminal, explicit recovery, old session rejected")
        c.quit()
    print("PASS resident-client/1 synthetic CPU workflow")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="resident client ") as tmp:
        main(Path(tmp))
