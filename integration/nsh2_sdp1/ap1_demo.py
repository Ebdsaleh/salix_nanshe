"""Offline Linux AP1 witness. Real resident llama.cpp, synthetic Qwen fixture.

Optional Linux CPU marker trial: --trained /absolute/path.gguf expected-sha256.
The caller supplies an approved model pin. No discovery, downloads or file imports.
Only the controller owns the authenticated sockets. The linked C++ fixture
supplies test snapshots and verifies AP1 receipts through its private pipes.
"""
import contextlib
import hashlib
import os
from pathlib import Path
import re
import secrets
import select
import signal
import stat
import socket
import struct
import subprocess
import sys
import tempfile
import time

from resident import pair
from tiny_model import write
from witness import BODY_BYTES, PROMPT_BYTES, Client, Codec, Tests, check, digest, frame, snapshot_rows, unpack


KEY = "56" * 16
QUESTION = "Name the function, its return value and the reference. Cite each A label."
MARKER = re.compile(rb"\b[0-9A-F]{12}\b")


def model_pin(model, expected):
    """Check the externally supplied identity in bounded memory. Never infer training from it."""
    check(model.is_absolute() and model.suffix.lower() == ".gguf" and model.resolve(strict=True) == model)
    check(re.fullmatch(r"[0-9a-f]{64}", expected))
    with os.fdopen(os.open(model, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK), "rb") as source:
        before = os.fstat(source.fileno())
        check(stat.S_ISREG(before.st_mode) and before.st_nlink == 1 and before.st_size >= 24)
        h = hashlib.sha256()
        block = source.read(1024 * 1024)
        check(block.startswith(b"GGUF"))
        if b"Untrained Nanshe CPU test" in block:
            raise ValueError("synthetic GGUF refused for the marker trial")
        while block:
            h.update(block)
            block = source.read(1024 * 1024)
        after = os.fstat(source.fileno())
        check((before.st_size, before.st_mtime_ns) == (after.st_size, after.st_mtime_ns))
        check(os.path.samestat(after, os.stat(model, follow_symlinks=False)))
        if h.hexdigest() != expected:
            raise ValueError("model SHA-256 mismatch")
    return expected


def score(answer, pins):
    # Conservative oracle. Both exact case-sensitive values must appear, with
    # the right label on each line. Extra, stale or swapped values fail.
    if len(pins) != 2 or pins[0] == pins[1]:
        return False
    seen = set()
    for row in answer.splitlines():
        for value in MARKER.findall(row):
            d = digest(value).hex()
            if d not in pins:
                return False
            index = pins.index(d)
            if set(re.findall(rb"\bA[0-9]+\b", row)) != {b"A2" if index else b"A1"}:
                return False
            if not index and not re.search(rb"\bbeacon\b", row):
                return False
            seen.add(index)
    return len(seen) == 2


def scorer_control():
    a, b = (secrets.token_hex(6).upper().encode("ascii") for _ in range(2))
    pins = [digest(value).hex() for value in (a, b)]
    good = b"[A1] beacon() = " + a + b"\n[A2] Reference: " + b
    check(score(good, pins) and not score(good, pins[::-1]))
    check(not score(good.replace(b"beacon", b"other"), pins))
    check(not score(good.replace(b"[A2]", b"[A1]"), pins))
    check(not score(b"Z", pins))
    return pins


def no_file_control(root, endpoint, model):
    control = root / "control"
    control.mkdir(mode=0o700)
    negative = scorer_control()
    client = Client(Tests(control, endpoint, Codec()), key=KEY, model=model, profile="qwen4",
                    supervised=True, settings=("--threads=4", "--context=2048", "--tokens=128"))
    try:
        client.start(BODY_BYTES, PROMPT_BYTES)
        client.prompt(QUESTION)
        check(client.ticket and client.result() == 1 and client.final[3] == 1)
        check(not score(client.body, negative))
        client.ack()
        print("PASS independent ordinary CPU no-file control", flush=True)
        return {digest(v).hex() for v in MARKER.findall(client.body)}
    finally:
        if client.proc.poll() is None:
            client.proc.kill()
        client.close()



@contextlib.contextmanager
def process(argv, **kwargs):
    child = subprocess.Popen(argv, **kwargs)
    try:
        yield child
    finally:
        if child.poll() is None:
            child.kill()
        child.wait(timeout=5)
        for stream in (child.stdin, child.stdout):
            if stream:
                stream.close()


class Witness(Client):
    """Reuse the ordinary Session, prompt, CancelAck, Final and pin checks."""
    session = None
    cancel_ack = None

    def receive(self):
        if self.cancel_ack:
            frame, self.cancel_ack = self.cancel_ack, None
            return frame
        frame = super().receive()
        if frame is not None and frame[0] == 8:
            self.session = frame[3]
        return frame

    def attachment(self):
        while True:
            data = self.record()
            check(data)
            frame = unpack(data)
            if frame[0] == 10:
                check(self.cancels == 1 and not self.cancel_ack)
                # Keep this for Client.result's ordinary sequence validation.
                self.cancel_ack = frame
                continue
            check(frame[0] in (33, 35, 37))
            return data


def retirement(channel, child):
    channel.settimeout(10)
    data, ancillary, flags, _ = channel.recvmsg(65536, socket.CMSG_SPACE(12))
    check(not flags & (socket.MSG_TRUNC | socket.MSG_CTRUNC))
    expected = struct.pack("3i", child.pid, os.getuid(), os.getgid())
    check(ancillary == [(socket.SOL_SOCKET, socket.SCM_CREDENTIALS, expected)])
    # AP1 suppresses previews. Any leaked preview or operation is an error.
    check(len(data) == 17 and data[:1] == b"D")
    serial, unloads = struct.unpack("<QQ", data[1:])
    check(serial and not unloads)


def pin(root, actor, require_terminal=True):
    paths = list(root.glob(".ap1-" + actor + "-*.pin"))
    check(len(paths) == 1)
    data = paths[0].read_bytes()
    check(data.startswith(b"JPN1") and digest(data[:-32]) == data[-32:])
    # Reconcile the actual JEV1 chain head and byte count, never use the
    # existence of a file alone as evidence of acknowledgment.
    n = struct.unpack_from("<I", data, 4)[0]
    pos = 8 + n + 32 + 1
    count, size = struct.unpack_from("<II", data, pos)
    head = data[pos + 8:pos + 40]
    report = data[pos + 40:-32]
    log = paths[0].with_suffix(".jev").read_bytes()
    check(len(log) == size and 0 < count <= 2048 and size <= 2 * 1024 * 1024)
    at, prior = 0, bytes(32)
    for seq in range(1, count + 1):
        length = struct.unpack_from("<I", log, at)[0]
        check(length <= 1024 and length + 36 <= size - at)
        event = log[at + 4:at + 4 + length]
        check(event.startswith(b"JEV1") and event[4:4 + n + 33] == data[8:pos])
        check(struct.unpack_from("<Q", event, 4 + n + 33)[0] == seq)
        check(event[4 + n + 41:4 + n + 73] == prior)
        prior = digest(event)
        at += length + 36
        check(prior == log[at - 32:at])
    check(at == size and head == prior)
    if require_terminal or report:
        check(report.startswith(b"ACR1") and report[6:6 + n + 32] == data[8:pos - 1])
        offset = 6 + n + 32 + 4
        check(report[offset] in (0, 1))
        offset += 1 + 32 * report[offset]
        check(report[offset:offset + 2] == bytes((int(actor == "c"), 5)))
        check(report[offset + 2:offset + 34] == head)


def relay(client, helper, mode, seen):
    pins = []
    def reply(text):
        helper.stdin.write((text + "\n").encode("ascii"))
        helper.stdin.flush()

    def line():
        check(select.select([helper.stdout], [], [], 10)[0])
        row = helper.stdout.readline(66000)
        check(row.endswith(b"\n"))
        return row.decode("ascii").strip()

    for _ in range(600):
        cmd, _, value = line().partition(" ")
        if cmd == "SCORE":
            check(mode == "markers" and not pins and client.ticket is None)
            pins = value.split()
            check(len(pins) == len(set(pins)) == 2 and not seen.intersection(pins))
            check(all(re.fullmatch(r"[0-9a-f]{64}", pin) for pin in pins))
            seen.update(pins)
        elif cmd == "READ":
            reply(client.attachment().hex())
        elif cmd == "SEND":
            packet = bytes.fromhex(value)
            check(unpack(packet)[0] in (32, 34, 35, 36, 38, 39))
            client.send(packet)
        elif cmd == "PROMPT":
            check(client.ticket is None)
            message = bytes.fromhex(value).decode("utf-8")
            if mode == "markers":
                check(pins and message == QUESTION and client.previous == "new")
            client.prompt(message)
            check(client.ticket)
            if mode == "stop":
                client.cancel()
            reply(str(client.ticket))
        elif cmd == "DENIED":
            check(client.ticket is None and (mode, value) in
                  (("denied", "MALWARE"), ("unavailable", "SCAN_UNAVAILABLE")))
            check(line() == "DONE" and helper.wait(timeout=5) == 0)
            client.finish(2)
            return
        elif cmd == "ABORTED":
            check(mode == "pre" and client.ticket is None and client.record() is None)
            client.finish(2)
            check(line() == "DONE" and helper.wait(timeout=5) == 0)
            return
        elif cmd == "RESULT":
            check(client.ticket and value == dict(stop="Cancelled", budget="Refused").get(mode, "Included"))
            break
        else:
            raise ValueError("unexpected fixture command")
    else:
        raise ValueError("fixture operation budget exceeded")

    result = client.result()
    if mode == "stop":
        check(result == 5 and not client.body and client.acks and client.final[1] == 8)
    elif mode == "budget":
        check(result == 3 and not client.body and not any(client.final[8:20]))
        check(client.final[1] == 13 and struct.unpack_from("<I", client.final, 32)[0] == 2)
    elif mode == "markers":
        check(result == 1 and client.final[1] == 1 and client.final[3] == 1)
        if not score(client.body, pins):
            raise ValueError("marker answer or attribution failed before acknowledgment")
    else:
        check(result == 1 and client.body == b"Z")
        if mode == "success":
            check(not score(client.body, scorer_control()))
            print("PASS marker scorer rejects constant synthetic answer, swapped and missing attributions")
    reply(client.final.hex())
    check(line() == "SETTLE")
    if mode == "late":
        # An Included proof establishes input coverage. It grants no
        # authority to publish history after Stop beats the commit point.
        check(client.eligible and not client.final[36] & 8)
        client.cancel()
        client.send(frame(6, 2, client.cancels + 1))
        client.s.shutdown(socket.SHUT_WR)
        client.finish(2)
        reply("NO")
    elif mode == "lost":
        client.finish(2)  # withhold ACK and require fail-closed retirement
        reply("LOST")
    else:
        client.ack()
        reply("COMMIT" if result == 1 else "NO")
    check(line() == "DONE" and helper.wait(timeout=5) == 0)


def ordinary(test, model, text):
    client = Client(test, key=KEY, model=model, profile="qwen4", supervised=True,
                    settings=("--threads=1", "--tokens=16"))
    try:
        client.start(BODY_BYTES, PROMPT_BYTES)
        client.prompt(text)
        check(client.ticket and client.result() == 1 and client.body == b"Z")
        client.ack()
        return client.saved()
    finally:
        if client.proc.poll() is None:
            client.proc.kill()
        client.close()


def run(root, endpoint, fixture, mode, supplied=None, seen=None):
    raw_mode = mode
    scan = mode.startswith("scan-")
    if scan:
        mode = mode[5:]
    sender, receiver = root / "sender", root / "receiver"
    for p in (root, sender, receiver):
        p.mkdir(mode=0o700)
    if supplied:
        check(mode == "markers")
        model, identity = supplied
        generation, threads, tokens = 240000, 4, 384
    else:
        check(mode != "markers")
        model = root / "qwen-synthetic.gguf"
        write(model, "qwen2", repeat=mode == "stop")
        identity = digest(model.read_bytes()).hex()
        generation, threads, tokens = 60000, 1, 16
        if mode == "success":
            try:
                model_pin(model, identity)
            except ValueError as e:
                check(str(e) == "synthetic GGUF refused for the marker trial")
            else:
                raise ValueError("synthetic GGUF unexpectedly accepted")
    test = Tests(receiver, endpoint, Codec())
    before = None
    if mode in ("success", "budget", "late"):
        before = ordinary(test, model, "Previous ordinary prompt")
    prior = test.pins.get(KEY, "new")
    controller, worker = pair()
    local, remote = pair()
    with controller, worker, local, remote:
        fd = remote.fileno()
        argv = [endpoint, "--resident-ap1-scan" if scan else "--resident-ap1", receiver, KEY, prior, "chat", "offline", "qwen4", model,
                str(fd), "--startup-v1", f"--threads={threads}", "--context=2048", f"--tokens={tokens}",
                f"--generation-ms={generation}"]
        with process(argv, stdin=worker, pass_fds=(fd,), start_new_session=True,
                     stderr=subprocess.DEVNULL if supplied else None) as child:
            worker.close()
            remote.close()
            bootstrap = Client(test, key=KEY, model=model,
                               connection=(child, controller))
            bootstrap.deadline = time.monotonic() + 120
            check(bootstrap.record() == b"\0" and controller.send(b"AP1") == 3)
            client = Witness(bootstrap.test, key=KEY, model=model, connection=(child, local))
            client.deadline = time.monotonic() + 5
            client.generation_ms = generation
            client.start(BODY_BYTES, PROMPT_BYTES)
            client.deadline = time.monotonic() + 30
            args = [fixture, sender, client.session.hex(), KEY, prior, identity, raw_mode]
            with process(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0) as helper:
                relay(client, helper, mode, seen)
            if mode in ("denied", "unavailable"):
                check(not client.path.exists() and KEY not in test.pins)
                pin(sender, "s")
                if mode == "denied":
                    pin(receiver, "c")
                    log = next(receiver.glob("*.jev")).read_bytes()
                    check(b"MALWARE" in log and b"Evaluate" not in log and b"Included" not in log)
                else:
                    check(not list(receiver.glob("*.jev")))
                print("PASS", raw_mode, "no prompt, model invocation or history commit")
                return
            if scan:
                for actor in (sender, receiver):
                    signed = next(actor.glob("*.scn")).read_bytes()
                    check(signed.count(b"SEV1SQR1") == 2 and signed.count(b"B05.FIXTURE") == 2)
                    check(b"juniper_spark" not in signed)
                print("PASS", raw_mode, "two signed fixture records per actor, no AV qualification")
            if mode not in ("lost", "pre", "late"):
                retirement(controller, child)
            committed = mode in ("success", "chart", "markers")
            if committed:
                check(client.saved() != before and digest(client.saved()).hex() == test.pins[KEY])
                check(all(marker not in client.saved() for marker in
                          (b"START_CALDER", b"END_CAIRN", b"BRAMBLE_", b"juniper_spark")))
            elif before:
                check(client.saved() == before and test.pins[KEY] == prior)
                print("PASS previous acknowledged snapshot byte-identical after", mode)
            else:
                check(not client.path.exists() and KEY not in test.pins)
            pin(receiver, "c", mode != "lost")
            pin(sender, "s", mode != "lost")
            if mode == "pre":
                print("PASS AP1 pre-prompt Abort, Cancelled receipt, no inference or history")
                return
            prompt, sampled, accepted = struct.unpack_from("<III", client.final, 4)
            print("PASS AP1", mode, "CPU supplied pin, A1/A2 matched" if supplied else "CPU synthetic", "final", client.outcome, "stop", client.final[1],
                  "prompt", prompt, "sampled", sampled, "accepted", accepted, "committed", committed,
                  "CancelAck", client.acks, "journals verified", flush=True)
    if mode == "success":
        reopened = ordinary(test, model, "Follow-up without attachments")
        rows = snapshot_rows(reopened, KEY, False)
        check(len(rows) == 3 and rows[0][3] == b"Previous ordinary prompt" and
              rows[1][3] == client.user and rows[2][3] == b"Follow-up without attachments")
        print("PASS ordinary -> fresh AP1 -> ordinary restart, 3 acknowledged pairs, no raw source replay")


if __name__ == "__main__":
    groups = {"T07": ("success", "chart", "budget"), "T08": ("pre", "stop", "lost", "late")}
    groups["Signed"] = ("scan-success", "scan-denied", "scan-budget", "scan-stop", "scan-late")
    groups["Unavailable"] = ("scan-unavailable",)
    with tempfile.TemporaryDirectory() as tmp:
        os.environ["HOME"] = tmp
        if sys.argv[3:4] == ["--trained"]:
            check(len(sys.argv) == 6)
            def expired(*_):
                raise TimeoutError("marker campaign exceeded wall bound")
            signal.signal(signal.SIGALRM, expired)
            signal.alarm(1400)
            model, identity = Path(sys.argv[4]), sys.argv[5].lower()
            try:
                model_pin(model, identity)
                print("CPU marker trial, operator-supplied model SHA verified. Training provenance is external.")
                seen = no_file_control(Path(tmp), sys.argv[1], model)
                for n in range(2):
                    run(Path(tmp) / str(n), sys.argv[1], sys.argv[2], "markers", (model, identity), seen)
                model_pin(model, identity)
            except OSError as e:
                raise SystemExit("CPU marker trial unavailable: " + type(e).__name__) from None
            finally:
                signal.alarm(0)
            print("PASS rotated CPU marker witness only. Joint T12 qualification remains separate.")
        else:
            for group in sys.argv[3:] or ("T07", "T08"):
                for mode in groups[group]:
                    run(Path(tmp) / mode, sys.argv[1], sys.argv[2], mode)
