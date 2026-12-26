"""Nanshe-owned private stdio bridge. Launch only with trusted local arguments."""
import hashlib
import json
import os
import queue
import secrets
import select
import socket
import struct
import subprocess
import sys
import threading
import time

from resident import Session, arguments
from witness import STARTUP_CODES, check, safe_literal

VERSION = "nanshe.resident-client/1"
OUTCOMES = {1: "completed", 2: "partial", 3: "refused", 4: "failed", 5: "cancelled"}
ERRORS = (ValueError, OSError, RuntimeError, struct.error, subprocess.SubprocessError)
MAX_LINE = 8192


def unique(items):
    fields = dict(items)
    check(len(fields) == len(items))
    return fields


def commands(inbox, signal):
    def post(item):
        inbox.put(item)
        if signal:
            try:
                signal.send(b"!")
            except BlockingIOError:
                pass

    # Only this thread reads stdin. Protocol state and writes stay on one thread.
    buf = bytearray()
    try:
        while True:
            data = os.read(0, 4096)
            if not data:
                return
            buf.extend(data)
            while b"\n" in buf:
                raw, _, buf = buf.partition(b"\n")
                if len(raw) > MAX_LINE:
                    return
                try:
                    obj = json.loads(raw.decode("utf8"), object_pairs_hook=unique)
                    check(type(obj) is dict)
                except (ValueError, RecursionError):
                    obj = {}
                post(obj)
            if len(buf) > MAX_LINE:
                return
    finally:
        post(None)


def discover(exe, profile):
    def query(name):
        result = subprocess.run([exe, "--describe-" + name], stdout=subprocess.PIPE,
                                stderr=subprocess.DEVNULL, timeout=5, check=True)
        check(len(result.stdout) <= 4096)
        data = json.loads(result.stdout, object_pairs_hook=unique)
        check(type(data) is dict)
        return data

    caps = query("service")
    cpu = query("resources")
    check(caps.get("contract") == "nanshe.nsh2-sdp1/1" and caps.get("mask") == 48
          and caps.get("experimental") is True and caps.get("online_default") is False
          and caps.get("max_prompt") == 1024 and caps.get("max_body") == 16384
          and type(caps.get("profiles")) is list and profile in caps["profiles"]
          and cpu.get("contract") == "nanshe.resources/1" and cpu.get("cpu_build") is True)
    mode = subprocess.run([exe, "--describe-resident-research"], stdout=subprocess.PIPE,
                          stderr=subprocess.DEVNULL, timeout=5, check=True).stdout.strip()
    check(mode in (b"live", b"scripted", b"unavailable"))
    return dict(resident_research=mode.decode("ascii"), service=caps["contract"], mask=48, experimental=True, profile=profile,
                backend="cpu", online=False, max_prompt=1024, max_body=16384,
                max_pairs=caps.get("max_pairs"), preview="SDP1", cancel=True, parallel=1)


class Connection(Session):
    display_terminal = False

    def __init__(self, owner):
        self.client = owner
        self.wake = owner.wake
        self.stop_on_preview = False
        super().__init__(owner.args)

    permissions = 0

    def negotiated(self, request):
        self.client.phase = "admission"
        self.client.cid = str(request.cid)
        self.client.send("negotiated", mask=48)

    def poll_control(self, request):
        self.client.controls()

    def settling(self, request):
        c = self.client
        self.final = request.final.hex()
        self.ack_sequence = request.cancels + 1
        self.backend = {1: "cpu", 2: "cuda", 3: "unverified", 4: "mock"}[request.final[3]]
        self.diagnostic = int.from_bytes(request.final[32:36], "little")
        check(self.backend in ("cpu", "unverified"))
        if request.outcome != 1:
            c.phase = "retiring"
            c.send("settling", outcome=request.outcome)
            return
        # Never commit a completed answer on behalf of a vanished consumer.
        # The receipt is automatic client staging, not a human confirmation.
        c.phase = "delivery"
        expected = dict(op="receipt", session=c.epoch, request=c.active, ticket=c.ticket,
                        correlation=c.cid, sha256=hashlib.sha256(request.body).hexdigest())
        c.send("delivery", text=request.body.decode(), sha256=expected["sha256"],
               final_hex=self.final, ack_sequence=self.ack_sequence)
        deadline = min(time.monotonic() + 4, request.deadline)
        while not c.closing:
            try:
                msg = c.inbox.get(timeout=max(0, deadline - time.monotonic()))
            except queue.Empty:
                break
            if time.monotonic() >= deadline:
                break
            if msg == expected and type(msg["request"]) is int:
                c.phase = "readback"
                return
            if msg and msg.get("op") == "receipt":
                c.reject("receipt_mismatch")
            else:
                c.dispatch(msg)
        raise RuntimeError("receipt missing")

    def event(self, name, **fields):
        c = self.client
        if name == "accepted":
            c.ticket = str(fields["ticket"])
            c.phase = "running"
            c.send("accepted")
        elif name == "research":
            c.send("research", status=fields["state_name"])
        elif name == "preview":
            c.send("preview", text=fields["text"], provisional=True)
        else:
            check(name == "terminal")
            c.args.pin = fields["pin"]
            fields.pop("ticket")
            fields["load_serial"] = str(fields["load_serial"])
            c.phase = "settled"
            c.send("terminal", result=OUTCOMES[fields["outcome"]], backend=self.backend,
                   diagnostic=self.diagnostic, final_hex=self.final, ack_sequence=self.ack_sequence,
                   cancel_sent=self.ack_sequence > 1, acknowledged=True, settled=True, **fields)
            c.active = c.ticket = c.cid = None
            c.phase = "ready"

    def idle(self):
        if self.port:
            pending = self.port.io(b"C")
        else:
            check(self.proc.poll() is None)
            pending = select.select([self.control], [], [], 0)[0]
        if pending:
            check(self.notice(1) == b"Y")
            if self.port:
                self.command(b"Q")
            return False
        return True


class Bridge:
    def __init__(self, args):
        self.args = args
        args.endpoint = args.endpoint.absolute()
        args.model = args.model.absolute()
        self.inbox = queue.Queue(16)
        self.wake = self.signal = None
        if os.name != "nt":
            self.wake, self.signal = socket.socketpair()
            self.signal.setblocking(False)
        self.epoch = secrets.token_hex(16)
        self.active = self.ticket = self.cid = self.conn = None
        self.phase = "offline"
        self.exit_error = False
        self.closing = False
        self.remaining = self.last = self.seq = 0
        self.book = None
        self.capabilities = None
        self.deadline = 0

    def send(self, event, **fields):
        self.seq += 1
        row = dict(contract=VERSION, session=self.epoch, seq=self.seq, event=event,
                   state=self.phase, request=self.active, ticket=self.ticket, correlation=self.cid)
        row.update(fields)
        print(json.dumps(row, ensure_ascii=True, separators=(",", ":")), flush=True)

    def status(self, event="status"):
        self.send(event, capabilities=self.capabilities, key=self.args.key,
                  accounting=self.book.status(bool(self.conn)) if self.book else None,
                  pid=self.conn.proc.pid if self.conn else None,
                  remaining=self.remaining, last=self.last, pin=self.args.pin)

    def connect(self):
        self.phase = "connecting"
        self.send("connecting")
        self.capabilities = discover(self.args.endpoint, self.args.profile)
        self.book = None
        self.conn = Connection(self)
        self.book = self.conn.book
        check(self.conn.notice(125) == b"\0")
        self.remaining = len(self.conn.channels)
        self.phase = "ready"
        self.deadline = time.monotonic() + 59
        self.status("ready")

    def disconnect(self, reason, graceful=False):
        if self.book:
            self.book.finish("disconnected")
        old, self.conn = self.conn, None
        code = None
        uncertain = self.phase == "readback"
        if old:
            try:
                if graceful:
                    old.command(b"Q")
            except ERRORS:
                reason = "transport_lost"
            try:
                code = old.close()
            except ERRORS:
                reason = "retirement_unconfirmed"
        self.remaining = 0
        if graceful and (code != 0 or reason == "transport_lost"):
            self.exit_error = True
        if old and old.port and code == -1:
            code = None
            reason = "retirement_unconfirmed"
        if self.phase == "delivery":
            reason = "receipt_missing"
        self.phase = "held" if uncertain or (old and code is None) else "offline"
        self.send("disconnected", reason=STARTUP_CODES.get(code, reason), exit=code,
                  uncertain=uncertain, recoverable=self.phase == "offline",
                  pin=self.args.pin)
        self.active = self.ticket = self.cid = None

    def reject(self, why):
        self.send("rejected", reason=why)

    def controls(self):
        # One read per poll keeps Cancel and transport deadlines serviceable.
        try:
            msg = self.inbox.get_nowait()
        except queue.Empty:
            return
        self.dispatch(msg)

    def dispatch(self, msg):
        if msg is None:
            self.closing = True
            if self.active:
                self.conn.stop = True
            return
        if msg.get("session") != self.epoch:
            return self.reject("session")
        op = msg.get("op")
        required = {"diag": {"turn"}, "status": set(), "close": set(), "recover": set(),
                    "submit": {"request", "text"}, "cancel": {"request", "ticket"}}
        if op == "submit" and "settings" in msg:
            required["submit"].add("settings")
        if type(op) is not str or op not in required or set(msg) != required[op] | {"op", "session"}:
            return self.reject("schema")
        if op == "diag":
            key = msg["turn"]
            if type(key) is not int or not self.book or key not in self.book.turns:
                return self.reject("unknown_turn")
            return self.send("diag", accounting=self.book.detail(key))
        if op == "status":
            return self.status()
        if op == "close":
            self.closing = True
            if self.active:
                self.conn.stop = True
            return
        if op == "recover":
            if self.phase != "offline":
                return self.reject("recovery_unavailable")
            self.epoch = secrets.token_hex(16)
            return self.connect()
        rid = msg["request"]
        if type(rid) is not int or not 1 <= rid <= 2147483647:
            return self.reject("request_id")
        if op == "cancel":
            if (self.phase != "running" or rid != self.active or msg["ticket"] != self.ticket
                    or self.conn.stop):
                return self.reject("not_active")
            self.conn.stop = True
            self.phase = "cancelling"
            return self.send("stop_requested")
        if self.phase != "ready" or self.closing:
            return self.reject("busy" if self.active else "offline")
        if rid <= self.last:
            return self.reject("replayed_request")
        text = msg["text"]
        try:
            check(isinstance(text, str) and text.strip() and len(text.encode()) <= 1024
                  and safe_literal(text.encode()) and not text.startswith("\ufeff")
                  and all(ch in "\r\n\t" or (ord(ch) >= 32 and ord(ch) != 127) for ch in text))
        except ValueError:
            return self.reject("prompt")
        permissions = 0
        if "settings" in msg:
            flags = ("local_notes", "online_research", "online", "fallback")
            policy = msg["settings"]
            if (type(policy) is not dict or set(policy) != set(flags)
                    or any(type(policy[k]) is not bool for k in flags)):
                return self.reject("settings")
            permissions = 16 + sum(1 << i for i, k in enumerate(flags) if policy[k])
        self.conn.permissions = permissions
        self.active = self.last = rid
        self.phase = "negotiating"
        self.conn.stop = False
        channel = self.conn.channels[-self.remaining]
        self.remaining -= 1
        self.conn.exchange(channel, text)
        self.deadline = time.monotonic() + 59
        if not self.remaining:
            self.disconnect("session_limit")
        elif not self.closing:
            self.status()

    def run(self):
        threading.Thread(target=commands, args=(self.inbox, self.signal), daemon=True).start()
        try:
            self.connect()
            while not self.closing:
                try:
                    if self.conn:
                        if not self.conn.idle():
                            self.disconnect("yielded")
                        elif time.monotonic() >= self.deadline:
                            self.disconnect("idle_timeout", True)
                    try:
                        msg = self.inbox.get(timeout=.025)
                    except queue.Empty:
                        continue
                    self.dispatch(msg)
                except ERRORS:
                    self.disconnect("startup_failed" if self.phase == "connecting" else "transport_lost")
        except ERRORS:
            self.disconnect("startup_failed")
            return 2
        finally:
            if self.conn:
                self.disconnect("closed", True)
        self.send("closed")
        return 2 if self.phase == "held" or self.exit_error else 0


if __name__ == "__main__":
    sys.exit(Bridge(arguments()).run())
