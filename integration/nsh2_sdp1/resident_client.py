"""Nanshe-owned private stdio bridge. Launch only with trusted local arguments."""
import hashlib
import json
import resident_idle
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

from model_catalog import Catalog
from resident import Session, arguments
from witness import STARTUP_CODES, check, safe_literal, PROMPT_BYTES, BODY_BYTES

VERSION = "nanshe.resident-client/1"
OUTCOMES = {1: "completed", 2: "partial", 3: "refused", 4: "failed", 5: "cancelled"}
ERRORS = (ValueError, OSError, RuntimeError, struct.error, subprocess.SubprocessError)

MAX_LINE = 32768  # includes escaped JSON text and bounded settings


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


def discover(exe, profile, layers=0, pci=None, policy=None):
    def query(name):
        result = subprocess.run([exe, "--describe-" + name], stdout=subprocess.PIPE,
                                stderr=subprocess.DEVNULL, timeout=5, check=True)
        check(len(result.stdout) <= 4096)
        data = json.loads(result.stdout, object_pairs_hook=unique)
        check(type(data) is dict)
        return data

    caps = query("service")
    capacity = query("capacity")
    check(capacity == dict(contract="nanshe.capacity/1", prompt_bytes=PROMPT_BYTES,
                           body_bytes=BODY_BYTES, snapshot_bytes=73728, max_pairs=4, mask=48))
    cpu = query("resources")
    check(caps.get("contract") == "nanshe.nsh2-sdp1/1" and caps.get("mask") == 48
          and caps.get("experimental") is True and caps.get("online_default") is False
          and caps.get("max_prompt") == 1024 and caps.get("max_body") == 16384
          and type(caps.get("profiles")) is list and profile in caps["profiles"]
          and cpu.get("contract") == "nanshe.resources/1" and cpu.get("cpu_build") is True)
    if layers:
        check(caps.get("cuda_build") is True and cpu.get("cuda_device") is True
              and 0 < (cpu.get("vram_free_bytes") or 0) <= (cpu.get("vram_total_bytes") or 0))
    mode = subprocess.run([exe, "--describe-resident-research"], stdout=subprocess.PIPE,
                          stderr=subprocess.DEVNULL, timeout=5, check=True).stdout.strip()
    check(mode in (b"live", b"scripted", b"unavailable"))
    extra = {}
    if policy and policy.generation_ms:
        limits = query("longform")
        check(limits.get("contract") == "nanshe.longform/1"
              and limits["context_min"] <= policy.context <= limits["context_max"]
              and policy.context % limits["step"] == 0
              and 0 <= policy.tokens <= limits["output_max"]
              and limits["generation_ms_min"] <= policy.generation_ms <= limits["generation_ms_max"])
        extra["longform"] = dict(contract=limits["contract"], context=policy.context,
                                 output=policy.tokens, generation_ms=policy.generation_ms)
    return dict(**extra, resident_research=mode.decode("ascii"), service=caps["contract"], mask=48, experimental=True, profile=profile,
                backend="cuda" if layers else "cpu", requested_layers=layers, cuda_pci=pci, online=False, evidence_integrity="held", max_prompt=PROMPT_BYTES, max_body=BODY_BYTES,
                max_pairs=caps.get("max_pairs"), preview="SDP1", cancel=True, parallel=1)


class Connection(Session):
    display_terminal = False

    def __init__(self, owner):
        self.client = owner
        self.used = 0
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
        # Session.exchange already validated placement before settlement.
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
        self.origin = args.key
        args.endpoint = args.endpoint.absolute()
        args.model = args.model.absolute()
        self.catalog = Catalog(args, unique) if args.catalog else None
        self.inbox = queue.Queue(16)
        self.wake = self.signal = None
        if os.name != "nt":
            self.wake, self.signal = socket.socketpair()
            self.signal.setblocking(False)
        self.epoch = secrets.token_hex(16)
        self.active = self.ticket = self.cid = self.conn = None
        self.phase = "offline"
        self.watch = False
        self.exit_error = False
        self.closing = False
        self.remaining = self.last = self.seq = 0
        self.book = None
        self.capabilities = None
        self.unloaded_deadline = 0

    def send(self, event, **fields):
        self.seq += 1
        row = dict(contract=VERSION, origin=self.origin, session=self.epoch, seq=self.seq, event=event,
                   state=self.phase, request=self.active, ticket=self.ticket, correlation=self.cid)
        row.update(fields)
        print(json.dumps(row, ensure_ascii=True, separators=(",", ":")), flush=True)

    def status(self, event="status"):
        extra = {"catalog": self.catalog.status()} if self.catalog else {}
        self.send(event, capabilities=self.capabilities, key=self.origin, idle=resident_idle.status(), **extra,
                  accounting=self.book.status(bool(self.conn)) if self.book else None,
                  pid=self.conn.proc.pid if self.conn else None,
                  remaining=self.remaining, last=self.last, pin=self.args.pin)

    def connect(self):
        self.args.transition = False
        self.phase = "connecting"
        self.send("connecting")
        self.capabilities = discover(self.args.endpoint, self.args.profile, self.args.gpu_layers, self.args.cuda_pci, self.args)
        self.book = None
        self.conn = Connection(self)
        self.book = self.conn.book
        check(self.conn.notice(125) == b"\0")
        if self.catalog:
            self.catalog.loaded()
            self.book.bind(self.catalog.entries[self.catalog.current], "answer", self.catalog.generation,
                           "loaded", self.catalog.pool)
        self.remaining = len(self.conn.channels)
        self.phase = "ready"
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
        if self.catalog and old:
            if self.phase == "held" and code is None:
                self.catalog.pending = True
            else:
                self.catalog.retired()
        if self.catalog:
            self.catalog.target = None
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

    def switch(self, mid):
        """Only called between settled turns. Never start a successor on uncertain retirement."""
        catalog = self.catalog
        self.phase = "transition"
        self.ticket = "load-" + secrets.token_hex(12)
        old, self.conn = self.conn, None
        self.cancel_load = False
        if old:
            try:
                old.command(b"Q")
            except ERRORS:
                pass
            try:
                code = old.close()
            except ERRORS:
                code = None
            if code != 0:
                catalog.pending = True
                self.phase = "held"
                self.exit_error = True
                self.send("transition_failed", reason="retirement_unconfirmed")
                self.active = self.ticket = None
                return False
            catalog.retired()
        self.capabilities = None
        self.book.serial = None
        self.book.resources = dict(rss_bytes=None, peak_bytes=None, sampled_at=None)
        catalog.configure(self.args, mid)
        candidate = None
        code = None
        try:
            caps = discover(self.args.endpoint, self.args.profile, self.args.gpu_layers, self.args.cuda_pci, self.args)
            self.args.transition = True
            candidate = Connection(self)
            if not candidate.port:
                check(candidate.notice(5) == b"L")
            self.send("loading", model=mid, pid=candidate.proc.pid, catalog=catalog.status())
            deadline = time.monotonic() + 125
            while time.monotonic() < deadline:
                self.controls()
                if self.cancel_load or self.closing:
                    break
                if candidate.port:
                    ready = candidate.port.io(b"C")
                    if not ready:
                        time.sleep(.002)
                else:
                    ready = select.select([candidate.control], [], [], .002)[0]
                if not ready:
                    continue
                check(candidate.notice(1) == b"\0")
                catalog.loaded()
                self.controls()
                if self.cancel_load or self.closing:
                    break
                self.capabilities = caps
                candidate.book = self.book
                self.conn = candidate
                self.ticket = None
                self.send("loaded", model=mid, generation=catalog.generation)
                return True
        except ERRORS:
            pass
        if candidate:
            try:
                candidate.command(b"Q")
            except ERRORS:
                pass
            try:
                if not candidate.port:
                    # Keep the controller alive while startup consumes the Stop.
                    candidate.proc.wait(timeout=12)
                    if not catalog.current and select.select([candidate.control], [], [], 0)[0]:
                        try:
                            if candidate.notice(1) == b"\0":
                                catalog.loaded()
                        except ERRORS:
                            pass
                code = candidate.close()
            except ERRORS:
                pass
            if code is None or (candidate.port and code == -1):
                catalog.pending = True
                self.exit_error = True
            else:
                catalog.retired()
        catalog.target = None
        self.phase = "held" if catalog.pending else "ready"
        reason = "retirement_unconfirmed" if catalog.pending else STARTUP_CODES.get(code, "load_failed")
        cancelled = (self.cancel_load or self.closing) and not catalog.pending and code in (0, 54)
        if reason in ("profile_mismatch", "gguf_header", "gguf_metadata", "context_size", "asset_changed"):
            catalog.faults[mid] = reason
        self.send("transition_cancelled" if cancelled else "transition_failed", model=mid,
                  reason="cancelled" if cancelled else reason, exit=code, committed=False,
                  pin=self.args.pin, catalog=catalog.status())
        self.active = self.ticket = None
        # Bound an empty bridge after a failed model transition only.
        self.unloaded_deadline = time.monotonic() + 610
        return False

    def dispatch(self, msg):
        if msg is None:
            self.closing = True
            if self.active and self.conn:
                self.conn.stop = True
            return
        if msg.get("session") != self.epoch:
            return self.reject("session")
        op = msg.get("op")
        required = {"plan": {"text","settings"}, "observe": set(), "disconnect": set(), "diag": {"turn"}, "status": set(), "close": set(), "recover": set(),
                    "submit": {"request", "text"}, "cancel": {"request", "ticket"}}
        if op == "submit" and self.catalog and "selection" in msg:
            required["submit"].add("selection")
        if op == "submit" and "settings" in msg:
            required["submit"].add("settings")
        if type(op) is not str or op not in required or set(msg) != required[op] | {"op", "session"}:
            return self.reject("schema")
        if op == "disconnect":
            if self.active or self.phase != "ready":
                return self.reject("busy" if self.active else "offline")
            return self.disconnect("operator", True)
        if op == "observe":
            if self.active or self.phase != "ready":
                return self.reject("busy" if self.active else "offline")
            state = self.args.store / "extensions"
            if state.is_symlink():
                return self.reject("unsafe_extension_state")
            try:
                raw = subprocess.run([self.args.endpoint, "--resident-extensions", state],
                                     stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                     stderr=subprocess.DEVNULL, timeout=5, check=True).stdout
                check(len(raw) <= 4096)
                records = {}
                for line in raw.decode("ascii").splitlines():
                    name, available, enabled = line.split()
                    check(name.isidentifier() and name not in records and
                          available in ("0","1") and enabled in ("0","1"))
                    records[name] = dict(available=available=="1", enabled=enabled=="1")
            except (ValueError, OSError, subprocess.SubprocessError):
                return self.reject("registry_unavailable")
            self.watch = True
            return self.send("extensions", records=records, store_id=hashlib.sha256(
                os.fsencode(os.path.normcase(self.args.store.resolve()))).hexdigest())
        if op == "diag":
            key = msg["turn"]
            if type(key) is not int or not self.book or key not in self.book.turns:
                return self.reject("unknown_turn")
            return self.send("diag", accounting=self.book.detail(key))
        if op == "status":
            return self.status()
        if op == "close":
            self.closing = True
            if self.active and self.conn:
                self.conn.stop = True
            return
        if op == "recover":
            if self.phase != "offline":
                return self.reject("recovery_unavailable")
            if self.catalog:
                mid = self.catalog.initial
                why = self.catalog.reason(mid)
                if why or self.catalog.attempts >= 16:
                    return self.reject(why or "transition_limit")
                self.catalog.configure(self.args, mid)
            self.epoch = secrets.token_hex(16)
            return self.connect()
        preview = op=="plan"
        if preview and not self.watch:
            return self.reject("observe_required")
        rid = self.last+1 if preview else msg["request"]
        if type(rid) is not int or not 1 <= rid <= 2147483647:
            return self.reject("request_id")
        if op == "cancel":
            if self.phase == "transition" and rid == self.active and msg["ticket"] == self.ticket and not self.cancel_load:
                self.cancel_load = True
                return self.send("stop_requested")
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
            check(isinstance(text, str) and text.strip() and len(text.encode()) <= PROMPT_BYTES
                  and safe_literal(text.encode()) and not text.startswith("\ufeff")
                  and all(ch in "\r\n\t" or (ord(ch) >= 32 and ord(ch) != 127) for ch in text))
        except ValueError:
            return self.reject("prompt")
        permissions = 0
        if "settings" in msg:
            flags = ("local_notes", "online_research", "online", "fallback")
            workspace = ("local_files", "project_context", "git_workspace", "build_evidence", "evidence_integrity")
            policy = msg["settings"]
            if (type(policy) is not dict or not set(flags) <= set(policy) <= set(flags + workspace)
                    or any(type(policy[k]) is not bool for k in policy)):
                return self.reject("settings")
            permissions = 16 + sum(1 << i for i, k in enumerate(flags) if policy[k])
            permissions |= sum(32 << i for i, k in enumerate(workspace) if policy.get(k))
        if self.catalog or self.watch:
            try:
                operation = Catalog.operation(self.args.endpoint, text, permissions)
            except ERRORS:
                return self.reject("plan_unavailable")
            if preview:
                return self.send("plan",operation=operation)
            need = {"read":32, "overview":64, "lookup":64, "status":128, "log":128,
                    "summary":256, "failures":256, "review":448, "detailed":6}.get(operation)
            if ((need and permissions & need != need) or (operation in ("list", "search") and not permissions & 1) or
                    (operation == "research" and permissions & 6 != 6)):
                if self.watch:
                    return self.send("rejected",reason="operation_disabled",operation=operation)
                return self.reject("operation_disabled")
            if self.watch and operation=="detailed" and len(text.encode())>200:
                return self.reject("research_limit_200_bytes")
        if self.catalog:
            selection = msg.get("selection", {"role": self.catalog.routes.get(operation, "answer")})
            mid, why = self.catalog.select(selection)
            if why:
                return self.reject(why)
            reuse = mid == self.catalog.current
            if not reuse and self.catalog.attempts >= 16:
                return self.reject("transition_limit")
            self.active = self.last = rid
            if reuse:
                self.catalog.entries[mid]["reuses"] += 1
            elif not self.switch(mid):
                return
            if self.watch:
                self.send("planned", operation=operation, role=selection["role"], model=mid)
            self.book.meta["plan"] = operation
            self.book.bind(self.catalog.entries[mid], selection["role"], self.catalog.generation,
                           "reuse" if reuse else "loaded", self.catalog.pool)
        self.conn.permissions = permissions
        self.active = self.last = rid
        self.phase = "negotiating"
        self.conn.stop = False
        channel = self.conn.channels[self.conn.used]
        self.conn.used += 1
        self.remaining -= 1
        check(self.conn.key == self.origin == self.args.key)
        self.conn.exchange(channel, text)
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
                    elif self.phase == "ready" and time.monotonic() >= self.unloaded_deadline:
                        self.disconnect("unloaded_supervision_timeout")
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
        self.send("closed", **({"catalog": self.catalog.status()} if self.catalog else {}))
        return 2 if self.phase == "held" or self.exit_error else 0


if __name__ == "__main__":
    try:
        bridge = Bridge(arguments(catalog=True))
    except (ValueError, OSError, RecursionError):
        sys.exit("Invalid or unavailable launch configuration")
    sys.exit(bridge.run())
