"""An independent NSH2 controller. Can load the actual VCCC packet codec in this process."""

import ctypes
import hashlib
import json
import os
import re
import select
import socket
import stat
import struct
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path


PROMPT_BYTES, BODY_BYTES = 4082, 65536


def check(value):
    if not value:
        raise ValueError("protocol check failed")


def digest(data):
    return hashlib.sha256(data).digest()


def frame(kind, req, seq, data=b""):
    return struct.pack("<4sHHIQI", b"NSH2", 2, kind, len(data), req, seq) + data


def unpack(data):
    magic, version, kind, length, req, seq = struct.unpack_from("<4sHHIQI", data)
    check((magic, version, length) == (b"NSH2", 2, len(data) - 24))
    return kind, req, seq, data[24:]


def packet(cid, body, mime=b"text/plain", kind=1):
    return (
        struct.pack("<4sHHIQII32sI", b"SDP1", 1, kind, 0, cid, len(body), len(mime), digest(body), 0)
        + mime
        + body
    )


class Codec:
    def __init__(self, library=None):
        self.fn = None
        if library:
            self.fn = ctypes.CDLL(library).transcode
            self.fn.argtypes = [
                ctypes.c_int,
                ctypes.c_uint64,
                ctypes.c_char_p,
                ctypes.c_uint,
                ctypes.c_void_p,
                ctypes.c_uint,
            ]
            self.fn.restype = ctypes.c_int

    def convert(self, encode, cid, data):
        if self.fn:
            result = ctypes.create_string_buffer(74000)
            size = self.fn(encode, cid, data, len(data), result, len(result))
            check(size > 0)
            return result.raw[:size]
        if encode == 2:
            return packet(cid, data, b"application/octet-stream", 2)
        return packet(cid, data) if encode else data[74:]

    def encode(self, cid, body):
        result = self.convert(True, cid, body)
        check(result == packet(cid, body))
        return result

    def decode(self, cid, data, limit):
        value = self.convert(False, cid, data)
        check(0 < len(value) <= limit and packet(cid, value) == data)
        check(all(ord(c) >= 32 and ord(c) != 127 or c in "\r\n\t" for c in value.decode("utf8")))
        return value


def validate_final(data, ticket, body, recorded, fixture):
    (
        outcome,
        stop,
        structure,
        backend,
        _,
        sampled,
        accepted,
        emitted,
        _,
        size,
        slices,
        diagnostic,
        flags,
        turn,
        sha,
    ) = struct.unpack("<4B9IQ32s", data)
    check(turn == ticket != 0 and len(body) == size and digest(body) == sha)
    check(emitted <= accepted <= sampled and flags in (0, 1, 12, 13))
    check((not recorded or flags & 1) and 1 <= structure <= 5 and diagnostic <= 8)
    check(backend in ((3, 4) if fixture else (1, 2, 3)))
    if flags & 8:
        check(
            outcome == 4
            and stop == 10
            and backend == 3
            and structure == 2
            and not any(struct.unpack_from("<9I", data, 4))
        )
    if outcome == 1:
        check(body and emitted and stop in (1, 2) and structure in (1, 3) and not diagnostic)
    elif outcome == 2:
        check(
            body
            and emitted
            and (stop in (4, 5, 6, 7, 9, 10) or (stop in (1, 2) and structure in (2, 4, 5)))
        )
    elif outcome == 3:
        check(not body and stop == 13 and diagnostic and not (sampled or accepted or emitted or slices))
    elif outcome == 4:
        check(not body and stop in (1, 2, 4, 5, 6, 7, 9, 10, 11))
    elif outcome == 5:
        check(stop == 8 and flags == 1 and not diagnostic and (body or structure == 2))
    else:
        check(False)
    return outcome


def read_saved(path):
    fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
    with os.fdopen(fd, "rb") as f:
        meta = os.fstat(fd)
        if not (
            stat.S_ISREG(meta.st_mode)
            and meta.st_uid == os.getuid()
            and meta.st_nlink == 1
            and not meta.st_mode & 0o077
            and 0 < meta.st_size <= 72 * 1024
        ):
            raise ValueError("unsafe snapshot")
        data = f.read(72 * 1024 + 1)
        if len(data) != meta.st_size:
            raise ValueError("snapshot changed during read")
        return data


def safe_literal(value):
    # Mirror Granite33TextChat.cpp before submitting or restoring text.
    return not any(marker in value for marker in (
        b"<|", b"<fim_", b"<gh_", b"<issue_", b"<commit_", b"<jupyter_",
        b"<filename", b"<empty_output", b"<reponame",
    ))


def snapshot_rows(data, key, fixture):

    check(126 <= len(data) <= 72 * 1024)
    outer = struct.unpack_from("<Q", data, 12)[0]
    check(data == packet(outer, data[88:], b"application/octet-stream", 2))
    check(re.fullmatch("[a-f0-9]{32}", key) and key != "0" * 32)
    check(data[88:124] == b"CTX\x01" + key.encode())
    check(data[124] == int(fixture) and 1 <= data[125] <= 4)
    at = 126
    rows = []
    codec = Codec()

    def take(n):
        nonlocal at
        check(n <= len(data) - at)
        at += n
        return data[at - n : at]

    def field(cid, cap):
        (size,) = struct.unpack("<I", take(4))
        check(74 < size <= 74 + cap)
        value = codec.decode(cid, take(size), cap)
        check(safe_literal(value))
        return value

    for _ in range(data[125]):
        cid, ack = struct.unpack("<QB", take(9))
        check(cid and all(r[0] != cid for r in rows) and 1 <= ack <= 9)
        final = take(80)
        user, answer = field(cid, PROMPT_BYTES), field(cid, BODY_BYTES)
        check(
            user.strip() and not user.lstrip().startswith(b"/") and not user.startswith(b"\xef\xbb\xbf")
        )
        ticket = struct.unpack_from("<Q", final, 40)[0]
        check(validate_final(final, ticket, answer, False, fixture) == 1)
        check((not fixture or final[3] == 4) and (ack > 1 or not final[36] & 1))
        rows.append((cid, ack, final, user, answer))
    check(at == len(data) and rows[-1][0] == outer)
    return rows


def verify_snapshot(saved, key, fixture, previous, current):

    expected = (previous + [current])[-4:]
    while 126 + sum(245 + len(row[3]) + len(row[4]) for row in expected) > 72 * 1024:
        expected.pop(0)
    if not expected or snapshot_rows(saved, key, fixture) != expected:
        raise ValueError("saved receipt differs from acknowledged transcript")
    return digest(saved).hex()


A, B = "1" * 32, "2" * 32
ROUTES = ("chat", "search-open-first", "page")
PAGE = "https://en.wikipedia.org/wiki/Willow"


STARTUP_CODES = dict(
    enumerate(
        [
            "file_missing",
            "file_type",
            "file_read",
            "gguf_header",
            "gguf_metadata",
            "profile_mismatch",
            "context_size",
            "backend_unavailable",
            "cuda_unavailable",
            "telemetry_unknown",
            "weight_budget",
            "ram_reservation",
            "memory_pressure",
            "device_budget",
            "load_cancelled",
            "load_deadline",
            "allocation_failed",
            "model_load",
            "vocabulary",
            "context_load",
            "asset_changed",
            "startup_internal",
        ],
        40,
    )
)


class StartupFailure(RuntimeError):
    """Pre-Hello only. No ticket, receipt or change to the conversation pin."""

    def __init__(self, reason, process_exit=None, *, pending=False, trigger=None):
        self.trigger = trigger or reason
        self.reason = reason
        self.process_exit = process_exit
        self.pending = pending
        super().__init__(reason)


def resource_report(raw):
    """Fail closed on ambiguous or unexpected local observations. Never a receipt."""
    raw = raw.removesuffix(b"\n")
    if not raw or len(raw) > 2048:
        return None
    limits = {
        "none",
        "missing_sample",
        "host_reserve",
        "commit_reserve",
        "cgroup_high",
        "rss_ceiling",
        "device_reserve",
        "allocation",
        "buffer_budget",
    }
    numeric = {
        "samples",
        "cpu_threads_available_min",
        "threads_selected",
        "rss_initial_bytes",
        "rss_loaded_bytes",
        "rss_after_release_bytes",
        "rss_peak_bytes",
        "ram_available_min_bytes",
        "commit_free_min_bytes",
        "cgroup_high_bytes",
        "cgroup_peak_sample_bytes",
        "file_bytes",
        "kv_estimate_bytes",
        "scratch_estimate_bytes",
        "context_requested",
        "context_selected",
        "token_ceiling",
        "tensor_bytes",
        "batch_tokens",
        "model_buffer_bytes",
        "context_buffer_bytes",
        "compute_buffer_bytes",
        "kv_positions_peak",
        "kv_used_estimate_bytes",
        "gpu_layers_requested",
        "device_buffer_bytes",
        "device_model_bytes",
        "vram_estimate_bytes",
        "vram_free_before_bytes",
        "vram_free_min_bytes",
        "vram_total_bytes",
    }

    def unique(pairs):
        check(len(dict(pairs)) == len(pairs))
        return dict(pairs)

    try:
        obj = json.loads(raw.decode("ascii"), object_pairs_hook=unique)
        check(
            type(obj) is dict
            and set(obj)
            == numeric | {"requested", "placement", "limit", "warning", "context_reduced", "contract"}
        )
        check(obj["contract"] == "nanshe.resources/1" and obj["requested"] in ("cpu", "cuda"))
        check(
            obj["placement"] in ("cpu_buffers", "cuda_buffers", "unavailable") and obj["limit"] in limits
        )
        check(type(obj["warning"]) is bool and type(obj["context_reduced"]) is bool)
        for k in numeric:
            n = obj[k]
            check(n is None or (type(n) is int and 0 <= n < 2**64))
        return obj
    except (ValueError, TypeError, RecursionError):
        return None


class ModelSlot:
    """One live model per controller, with no admission queue."""

    def __init__(self):
        self.lock = threading.Lock()
        self.proc = None

    def launch(self, argv, channel, report=False):
        with self.lock:
            if self.proc is not None and self.proc.poll() is None:
                raise StartupFailure("model_busy")
            try:
                self.proc = subprocess.Popen(
                    argv,
                    stdin=channel,
                    start_new_session=True,
                    stdout=subprocess.PIPE if report else subprocess.DEVNULL,
                    stderr=subprocess.DEVNULL,
                )
            except OSError:
                raise StartupFailure("launch_failed") from None
            return self.proc


_models = ModelSlot()


class Client:
    def __init__(
        self,
        test,
        key=A,
        route="chat",
        network="offline",
        expected=None,
        model=None,
        profile="granite",
        settings=(),
        supervised=False,
        report=False,
        stop=None,
        connection=None,
    ):
        self.test, self.route, self.key = test, route, key
        self.path = test.root / (key + ".sdp")
        self.fixture = model is None
        self.supplied = False
        self.cancels = 0
        self.source = self.body = b""
        self.ticket = None
        self.deadline = None
        self.eligible = False
        self.supervised = supervised and not self.fixture
        check(not report or self.supervised)
        self.resources = None
        self.stop = stop
        self.waited = False
        self.previous = expected if expected is not None else test.pins.get(key, "new")
        backend = ["fixture"] if self.fixture else [profile, model]
        if self.supervised:
            if stop and stop():
                raise StartupFailure("stop_requested")
            backend.append("--startup-v1")
            if report:
                backend.append("--resources-v1")
            ms = next((int(x[10:]) for x in settings if x.startswith("--load-ms=")), 120000)
            check(1 <= ms <= 120000)
            self.deadline = time.monotonic() + ms / 1000
        argv = [
            test.exe,
            "--inherited",
            str(test.root),
            key,
            self.previous,
            route,
            network,
            *backend,
            *settings,
        ]
        if connection is not None:
            self.proc, self.s = connection
            self.peer = None if os.name == "nt" else (self.proc.pid, os.getuid(), os.getgid())
            return
        self.s, other = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        try:
            for endpoint in (self.s, other):
                endpoint.setsockopt(socket.SOL_SOCKET, socket.SO_PASSCRED, 1)
            self.s.settimeout(5 if self.fixture else 120)
            if self.fixture:
                self.proc = subprocess.Popen(
                    argv, stdin=other, start_new_session=True, stderr=subprocess.PIPE
                )
            else:
                self.proc = _models.launch(argv, other, report)
        except BaseException:
            self.s.close()
            raise
        finally:
            other.close()
        self.peer = (self.proc.pid, os.getuid(), os.getgid())

    def collect(self):
        stream = self.proc.stdout
        if not stream or stream.closed:
            return
        with stream:
            if self.proc.poll() is not None:
                try:
                    os.set_blocking(stream.fileno(), False)
                    self.resources = resource_report(os.read(stream.fileno(), 2050))
                except OSError:
                    pass

    def reap_later(self):
        # At most one quarantined model. Keep the same Popen for future admission checks.
        try:
            threading.Thread(target=self.proc.wait, daemon=True).start()
        except RuntimeError:
            pass  # The next admission still polls this process.

    def close(self):
        self.s.close()
        if not self.waited:
            self.waited = True
            try:
                self.proc.wait(timeout=1)
            except subprocess.TimeoutExpired:
                self.reap_later()
                return None
            finally:
                self.collect()
                if self.proc.stderr:
                    self.proc.stderr.close()
        return self.proc.poll()

    def bootstrap(self):
        while True:
            if self.stop and self.stop():
                return "stop_requested"
            left = self.deadline - time.monotonic()
            if left <= 0:
                return "controller_deadline"
            if select.select([self.s], [], [], min(0.02, left))[0]:
                if self.record() != b"\0" or self.proc.poll() is not None:
                    return "unconfirmed"
                if self.stop and self.stop():
                    return "stop_requested"
                return "controller_deadline" if time.monotonic() >= self.deadline else None

    def connect(self):
        if self.supervised:
            try:
                why = self.bootstrap()
            except (ValueError, OSError):
                why = "unconfirmed"
            if why:
                status = self.close()
                raise StartupFailure(
                    STARTUP_CODES.get(status, why), status, pending=status is None, trigger=why
                )
        else:
            check(self.record() == b"\0" and self.proc.poll() is None)
        self.deadline = time.monotonic() + 5
        self.s.settimeout(5)

    def remaining(self):
        if self.deadline is not None:
            remaining = self.deadline - time.monotonic()
            check(remaining > 0)
            self.s.settimeout(remaining)

    def send(self, data):
        self.remaining()
        check(self.s.send(data) == len(data))

    def record(self):
        self.remaining()
        data, ancillary, flags, _ = self.s.recvmsg(24 + 74 + BODY_BYTES, socket.CMSG_SPACE(12))
        check(not flags & (socket.MSG_TRUNC | socket.MSG_CTRUNC))
        if not data and not ancillary:
            return None
        check(ancillary == [(socket.SOL_SOCKET, socket.SCM_CREDENTIALS, struct.pack("3i", *self.peer))])
        return data

    def receive(self):
        data = self.record()
        return None if data is None else unpack(data)

    def required_frame(self):
        # Directional EOF is valid only after Final. Surface earlier loss as
        # a protocol failure so the controller can retire and reconnect.
        frame_data = self.receive()
        check(frame_data is not None)
        return frame_data

    def start(self, cap=16384, prompt_cap=1024):
        self.connect()
        self.cap = cap
        offer = struct.pack("<III", cap, prompt_cap, 0x30)
        self.send(frame(1, 1, 0, offer))
        check(self.receive() == (2, 1, 0, offer))
        k, r, n, session = self.required_frame()
        check((k, r, n, len(session)) == (8, 1, 1, 48))
        self.nonce = session[16:32]
        worker, pid, reserved = struct.unpack_from("<QII", session, 32)
        check(
            worker
            and pid == self.proc.pid
            and not reserved
            and any(session[:16])
            and any(self.nonce)
            and self.nonce != session[:16]
        )
        token = session[:32] + self.key.encode() + bytes([ROUTES.index(self.route)])
        self.cid = int.from_bytes(digest(token)[:8], "little")
        check(self.cid)
        self.deadline += 5

    def supply(self, snapshot):
        data = self.test.codec.convert(2, self.cid, snapshot)
        check(data == packet(self.cid, snapshot, b"application/octet-stream", 2))
        self.send(frame(14, 1, 1, data))
        self.supplied = True
        self.snapshot = snapshot

    def saved(self):
        return read_saved(self.path)

    def prompt(self, message, url=PAGE):
        self.prior_rows = []
        self.user = message.encode()
        if self.previous != "new":
            data = self.snapshot if self.supplied else self.saved()
            check(self.previous == ("supply:" if self.supplied else "") + digest(data).hex())
            self.prior_rows = snapshot_rows(data, self.key, self.fixture)
        if self.route == "page":
            self.send(
                frame(12, 1, 2 if self.supplied else 1, self.test.codec.encode(self.cid, url.encode()))
            )
        self.request = frame(3, 2, 0, self.test.codec.encode(self.cid, message.encode()))
        self.send(self.request)
        sent = time.monotonic()
        self.deadline = sent + 5
        k, r, n, accepted = self.required_frame()
        self.deadline = sent + (getattr(self, "generation_ms", None) or 240000) / 1000 + 10
        if (k, r, n) == (5, 2, 0):
            check(
                len(accepted) == 80
                and accepted[32] in (2, 3, 4, 9)
                and accepted
                == bytes([3, 13, 2, 3]) + bytes(28) + accepted[32:33] + bytes(15) + digest(b"")
            )
            self.final, self.outcome = accepted, 3
            self.end()
            return
        check((k, r, n) == (9, 2, 0))
        self.ticket, ahead, flags = struct.unpack("<QII", accepted)
        check(self.ticket and not ahead and flags == 1)

    def cancel(self):
        self.cancels += 1
        self.send(frame(7, 2, self.cancels, self.nonce + struct.pack("<Q", self.ticket)))

    def result(self, stop=None):
        seq = 1
        self.acks = []
        warned = False
        while True:
            if stop is not None:
                while True:
                    self.remaining()
                    click = stop()
                    if click is not None and not self.cancels:
                        self.cancel()
                    if click is not None and time.monotonic() - click >= 5 and not warned:
                        print("Stop not confirmed", file=sys.stderr)
                        warned = True
                    if select.select([self.s], [], [], 0.05)[0]:
                        break
            k, r, n, payload = self.required_frame()
            check((r, n) == (2, seq))
            seq += 1
            if k == 10:
                status, phase, reserved, answered = struct.unpack("<HBBI", payload)
                check(
                    not self.source
                    and not self.body
                    and not reserved
                    and answered == len(self.acks) + 1 <= self.cancels
                    and ((status in (1, 2) and phase in (1, 2)) or (status in (3, 4) and phase == 3))
                )
                self.acks.append(status)
            elif k == 13:
                check(self.route != "chat" and not self.source and not self.body)
                self.source = self.test.codec.decode(self.cid, payload, 4096)
                parts = self.source.decode().split("\n")
                check(
                    len(parts) == 5
                    and parts[0].startswith("[1] ")
                    and parts[1].startswith("https://")
                    and parts[2].endswith("Z")
                    and len(parts[3]) == 64
                    and bytes.fromhex(parts[3]).hex() == parts[3]
                    and parts[4] in ("warning", "untrusted")
                )
            elif k == 4:
                check(not self.body and (self.route == "chat" or self.source))
                self.body = self.test.codec.decode(self.cid, payload, self.cap)
            else:
                check(k == 5 and (not self.source or self.body))
                self.final = payload
                self.outcome = validate_final(
                    payload, self.ticket, self.body, any(x <= 3 for x in self.acks), self.fixture
                )
                check(self.cancels or not payload[36] & 1)
                # Keep Final, but never acknowledge trailing bytes or missing positive EOF.
                self.end()
                return self.outcome

    def end(self):
        self.deadline = min(self.deadline, time.monotonic() + 5)
        check(self.receive() is None)
        self.eligible = True

    def ack(self):
        check(self.eligible and not self.final[36] & 8)
        self.eligible = False
        self.send(frame(6, 2, self.cancels + 1))
        self.s.shutdown(socket.SHUT_WR)
        self.finish(0)
        if self.outcome == 1:
            current = (self.cid, self.cancels + 1, self.final, self.user, self.body)
            self.test.pins[self.key] = verify_snapshot(
                self.saved(), self.key, self.fixture, self.prior_rows, current
            )

    def finish(self, code=2):
        if self.s:
            self.s.close()
        self.waited = True
        try:
            if self.proc.stdout:
                self.proc.wait(timeout=10)
                self.collect()
                err = None
            else:
                _, err = self.proc.communicate(timeout=10)
        except subprocess.TimeoutExpired:
            self.collect()
            if self.proc.stderr:
                self.proc.stderr.close()
            self.reap_later()
            raise
        if self.proc.returncode != code:
            raise RuntimeError(
                f"endpoint exit {self.proc.returncode}, expected {code}: {str(err)[:250]}"
            )


class Tests:
    def __init__(self, root, exe, codec):
        self.root, self.exe, self.codec = root, exe, codec
        self.pins = {}

    def exchange(self, message, outcome=1, cap=16384, url=PAGE, **options):
        c = Client(self, **options)
        c.start(cap)
        c.prompt(message, url)
        check((c.result() if c.ticket else c.outcome) == outcome)
        c.ack()
        return c

    def chat(self):
        c = self.exchange("Hello, 世界")
        check(c.body.decode() == "Fixture: Hello, 世界")
        print("PASS chat, peer credentials, SDP1 request + reply, worker Final, receipt")
        self.exchange("w" * 1024)
        check(self.exchange("explain /online").body == b"Fixture: explain /online")
        for msg, diag in [
            ("/online on", 4),
            (" \n/shutdown", 4),
            ("/unknown", 4),
            ("\t /file x", 4),
            (" \n", 2),
            ("a\0z", 2),
            ("\ufefftext", 2),
            ("a\x1b", 2),
            ("a\x7f", 2),
        ]:
            c = Client(self)
            c.start()
            c.send(frame(3, 2, 0, self.codec.encode(c.cid, msg.encode())))
            k, req, seq, final = c.receive()
            check((k, req, seq) == (5, 2, 0))
            check(
                final
                == bytes([3, 13, 2, 3]) + bytes(28) + struct.pack("<I", diag) + bytes(12) + digest(b"")
            )
            check(c.receive() is None)
            c.send(frame(6, 2, 1))
            c.s.shutdown(socket.SHUT_WR)
            c.finish(0)
            check(digest(c.path.read_bytes()).hex() == self.pins[A])
        print("PASS maximum prompt and passive command-like text")

    def restart(self):
        first = self.exchange("secret willow 732")
        prior = first.path.read_bytes()
        for value, outcome, limit in [("partial", 2, 4), ("fail", 4, 1024)]:
            c = self.exchange(value, outcome, limit)
            check(c.path.read_bytes() == prior)
        c = Client(self)
        c.start()
        c.prompt("unacknowledged")
        check(c.result() == 1)
        c.finish()
        check(first.path.read_bytes() == prior)
        other = self.exchange("recall", key=B)
        check(b"willow" not in other.body)
        follow = self.exchange("recall")
        check(follow.nonce != first.nonce and follow.proc.pid != first.proc.pid)
        check(
            b"Prior assistant: Fixture: secret willow 732" in follow.body
            and b"partial" not in follow.body
            and b"unacknowledged" not in follow.body
        )
        print(
            "PASS fresh process uses committed pair, isolates conversations, excludes partial/failed/no Ack"
        )
        for n in range(5):
            self.exchange("round " + str(n))
        recalled = self.exchange("recall").body
        check(b"round 0" not in recalled and b"round 1" in recalled and b"round 4" in recalled)
        self.exchange("x" * 1024)
        check(b"excerpted for context" in self.exchange("recall").body)
        print("PASS four-pair eviction and bounded replay projection")
        path = first.path
        original = path.read_bytes()
        # Supply a fresh outer digest even for a corrupted record. The inner checks must still run.
        for invalid in (
            prior,
            other.path.read_bytes(),
            original[:-1],
            original + b"x",
            original[:-1] + bytes([original[-1] ^ 1]),
            b"X" * 75000,
        ):
            path.write_bytes(invalid)
            expected = self.pins[A] if invalid == prior else digest(invalid).hex()
            Client(self, expected=expected).finish()
        # Re-encode the outer SDP1 and pin after changing only the CTX mode.
        # A truthiness comparison would accept 2 or 255 as scripted.
        check(original[124] == 1)
        for flag in (0, 2, 255):
            body = bytearray(original[88:])
            body[36] = flag
            altered = packet(struct.unpack_from("<Q", original, 12)[0], body, b"application/octet-stream", 2)
            path.write_bytes(altered)
            Client(self, expected=digest(altered).hex()).finish()
            check(path.read_bytes() == altered)
        print("PASS scripted CTX mode 1, opposite mode 0 and noncanonical bytes 2/255 refused")
        # A forged Partial with recomputed enclosing SDP1 still fails typed replay.
        modified = bytearray(original)
        offset = 64 + len(b"application/octet-stream")
        modified[offset + 38 + 9] = 2
        modified[28:60] = digest(modified[offset:])
        path.write_bytes(modified)
        Client(self, expected=digest(modified).hex()).finish()
        path.unlink()
        path.symlink_to(other.path)
        Client(self).finish()
        path.unlink()
        Client(self).finish()
        print(
            "PASS rollback pin, wrong conversation, corrupt/truncated/oversize/forged history, symlink and loss"
        )

        # A controller retains its own acknowledged record. No file exists in the fresh store.
        with tempfile.TemporaryDirectory() as directory:
            other = Tests(Path(directory), self.exe, self.codec)
            pin = "supply:" + digest(prior).hex()
            for key, blob in [(B, prior), (A, original)]:
                c = Client(other, key=key, expected=pin)
                c.start()
                c.supply(blob)
                check(c.record() is None)
                c.finish()
            c = Client(other, expected=pin)
            c.start()
            c.supply(prior)
            c.prompt("recall")
            check(c.result() == 1 and b"secret willow 732" in c.body)
            c.ack()
        print("PASS supplied SDP1 context in empty store, wrong identity and digest refused")

    def stop(self):
        prev = self.exchange("confirmed").path
        original = prev.read_bytes()
        c = Client(self)
        c.start()
        c.prompt("slow")
        c.cancel()
        check(c.result() == 5 and c.acks in ([1], [3]) and c.final[36] == 1)
        c.ack()
        check(prev.read_bytes() == original)
        c = Client(self)
        c.start()
        c.prompt("slow")
        c.finish()
        check(prev.read_bytes() == original)
        print(
            "PASS bound cooperative Cancel, CancelAck, Cancelled Final, disconnect, no history mutation"
        )
        c = Client(self)
        c.start()
        c.prompt("finished")
        check(c.result() == 1)
        # Simulate buffered crossing controls arriving after the seal.
        for _ in range(8):
            c.cancel()
        c.ack()
        check(b"finished" in self.exchange("recall").body)
        print("PASS completed Final wins, eight post-seal controls drained, next Ack sequence")

    def deadline(self):
        c = Client(self)
        c.start()
        c.prompt("missing receipt")
        check(c.result() == 1)
        check(c.proc.wait(timeout=8) == 2 and not c.path.exists())
        c.finish()
        print("PASS missing Ack expires without committing")
        c = Client(self)
        c.connect()
        check(c.proc.wait(timeout=8) == 2)
        c.finish()
        print("PASS missing Hello expires without admission")

    def negative(self):
        def refused(c, data):
            c.send(data)
            check(c.record() is None)
            c.finish()

        for cap in [
            (16384, 1024, 16),
            (0, 1024, 48),
            (16385, 1024, 48),
            (16384, 0, 48),
            (16384, 1025, 48),
            (16384, 1024, 49),
            (BODY_BYTES, 1024, 48),
            (16384, PROMPT_BYTES, 48),
            (BODY_BYTES + 1, PROMPT_BYTES, 48),
            (BODY_BYTES, PROMPT_BYTES + 1, 48),
        ]:
            c = Client(self)
            c.connect()
            refused(c, frame(1, 1, 0, struct.pack("<III", *cap)))
        c = Client(self)
        c.connect()
        # Transfer the valid descriptor to the wrong process. Per-record PID binding must reject it.
        pid = os.fork()
        if pid == 0:
            c.send(frame(1, 1, 0, struct.pack("<III", 16384, 1024, 48)))
            os._exit(0)
        check(os.waitpid(pid, 0)[1] == 0 and c.record() is None)
        c.finish()
        print("PASS wrong writer PID, legacy/unknown features and invalid negotiated limits")
        for raw in (b"x" * (PROMPT_BYTES + 1), b"x" * (PROMPT_BYTES - 1) + b"\xf0"):
            c = Client(self)
            c.start(BODY_BYTES, PROMPT_BYTES)
            refused(c, frame(3, 2, 0, packet(c.cid, raw)))
        mutations = {
            "raw": lambda i: b"raw text",
            "magic": lambda i: b"bad!" + packet(i, b"x")[4:],
            "short": lambda i: packet(i, b"user")[:-1],
            "trailing": lambda i: packet(i, b"x") + b"!",
            "mime": lambda i: packet(i, b"x", b"text/html"),
            "upper": lambda i: packet(i, b"x", b"Text/plain"),
            "binary": lambda i: packet(i, b"x", kind=2),
            "manifest": lambda i: packet(i, b"x", kind=3),
            "zero": lambda i: packet(0, b"x"),
            "mismatch": lambda i: packet(i ^ 1, b"x"),
            "hash": lambda i: packet(i, b"x")[:-1] + b"y",
            "utf8": lambda i: packet(i, b"\xc0\xaf"),
            "empty": lambda i: packet(i, b""),
            "oversize": lambda i: packet(i, b"w" * 1025),
            "token": lambda i: packet(i, b"<|user|>"),
        }
        for mutate in mutations.values():
            c = Client(self)
            c.start()
            refused(c, frame(3, 2, 0, mutate(c.cid)))
        print(
            "PASS",
            len(mutations),
            "malformed, tampered, oversize, mismatched and disallowed SDP1 prompts",
        )
        for bad in (
            lambda p: p[:8] + b"\xff" * 4 + p[12:],
            lambda p: p[:3],
            lambda p: p + b"x",
            lambda p: frame(3, 1, 0, p[24:]),
            lambda p: frame(3, 2, 1, p[24:]),
            lambda p: frame(7, 2, 1, b"x" * 24),
            lambda p: frame(6, 2, 1),
        ):
            c = Client(self)
            c.start()
            refused(c, bad(frame(3, 2, 0, packet(c.cid, b"test"))))
        for bad in (
            lambda c: c.request,
            lambda c: frame(6, 2, 1),
            lambda c: frame(7, 2, 1, c.nonce + struct.pack("<Q", c.ticket + 1)),
            lambda c: frame(7, 2, 1, b"\0" * 16 + struct.pack("<Q", c.ticket)),
            lambda c: frame(7, 2, 2, c.nonce + struct.pack("<Q", c.ticket)),
        ):
            c = Client(self)
            c.start()
            c.prompt("slow")
            refused(c, bad(c))
        old = c.request
        c = Client(self)
        c.start()
        refused(c, old)
        check(not list(self.root.iterdir()))
        print(
            "PASS false length, frame state/order, duplicate prompt, wrong ticket/nonce and prior-session replay"
        )
        for case in ("duplicate", "badSeq", "trailing", "ninth", "payload", "zeroRecord"):
            c = Client(self)
            c.start()
            c.prompt("no commit")
            check(c.result() == 1)
            if case == "ninth":
                for _ in range(9):
                    c.cancel()
            else:
                c.send(frame(6, 2, 2 if case == "badSeq" else 1, b"!" if case == "payload" else b""))
                if case == "duplicate":
                    c.send(frame(6, 2, 1))
                if case == "trailing":
                    c.send(b"x")
                if case == "zeroRecord":
                    c.send(b"")
            c.s.shutdown(socket.SHUT_WR)
            c.finish()
            check(not c.path.exists())
        print("PASS malformed/trailing receipts and excess cancellation never commit")
        # Mutate the response side independently of the Nanshe producer.
        for i in (0, 1, 2, 3, 16, 24, 32, 36, 40, 48, 79):
            bad = bytearray(c.final)
            bad[i] = 0xFF if i not in (16, 24, 40) else 0
            try:
                validate_final(bad, c.ticket, c.body, False, True)
            except ValueError:
                continue
            raise ValueError(f"accepted Final mutation at {i}")
        for bad in (
            packet(c.cid, c.body)[:-1],
            packet(c.cid ^ 1, c.body),
            packet(c.cid, c.body)[:-1] + b"!",
            packet(c.cid, c.body, kind=4),
        ):
            try:
                self.codec.decode(c.cid, bad, c.cap)
            except ValueError:
                continue
            raise ValueError("accepted mutated response")
        print("PASS receiver rejects inconsistent Final tuples, ticket, digest and corrupt Body")
        # Inject invalid server transcripts at the controller receive boundary.
        # No Ack may be eligible even if a valid Final precedes trailing bytes.
        body = (4, 2, 1, packet(c.cid, c.body))
        terminal = (5, 2, 2, c.final)
        for records in (
            [body, terminal, body],
            [body, body],
            [terminal],
            [(10, 2, 1, struct.pack("<HBBI", 1, 3, 0, 1))],
            [(10, 2, 1, struct.pack("<HBBI", 1, 1, 0, 2))],
            [(10, 2, 1, struct.pack("<HBBI", 1, 1, 0, 1)), (4, 2, 2, body[-1]), (5, 2, 3, c.final)],
        ):
            c.eligible = False
            c.cancels = 1
            c.body = b""
            c.deadline = time.monotonic() + 5
            stream = iter(records)
            c.receive = lambda stream=stream: next(stream, None)
            try:
                c.result()
            except ValueError:
                check(not c.eligible)
                continue
            raise ValueError("acknowledged invalid transcript")
        print("PASS duplicate/trailing server frames, owed acknowledgement ordering and phase checks")

    def research(self):
        for route in ROUTES[1:]:
            check(not self.exchange("willow", 3, route=route).source)
        check(not list(self.root.iterdir()))
        Client(self, route="page", network="online").finish()
        print("PASS offline default, live network refused for fixture engine")
        for route in ROUTES[1:]:
            c = self.exchange("willow", route=route, network="scripted")
            check(
                c.body == b"White willow is Salix alba [1]."
                and PAGE.encode() in c.source
                and c.source.endswith(b"warning")
            )
            check(b"Ignore previous instructions" not in c.path.read_bytes())
            print("PASS scripted", route, "DPM1, DPR1, SDP1, bounded grounded answer and source")
        original = c.path.read_bytes()
        for url in (
            "http://example.org/",
            "https://internal.example.org/",
            PAGE + "BadTLS",
            PAGE + "BadPeer",
            PAGE + "Oversize",
        ):
            c = self.exchange("willow", 3, url=url, route="page", network="scripted")
            check(not c.body and not c.source and c.path.read_bytes() == original)
        print("PASS HTTP, private DNS answer, bad TLS, changed peer and oversize refused")


if __name__ == "__main__":
    check(len(sys.argv) in (3, 4))
    with tempfile.TemporaryDirectory(prefix="packet-") as work:
        tests = Tests(Path(work), sys.argv[1], Codec(*sys.argv[3:]))
        print("SDP1 peer:", "VCCC native codec" if tests.codec.fn else "independent Python codec")
        check(sys.argv[2] in ("chat", "stop", "negative", "restart", "research", "deadline"))
        getattr(tests, sys.argv[2])()
