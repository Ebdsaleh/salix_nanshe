"""Linux and Windows local operator client. One model, fresh NSH2 connection per prompt."""
import argparse
import resident_idle
import secrets
from accounting import Accounting, OUTCOMES
import json
import os
from pathlib import Path
import queue
import threading
import re
import select
import signal
import socket
import struct
import subprocess
import sys
import time
from witness import Client, Tests, Codec, check, STARTUP_CODES, PROMPT_BYTES, BODY_BYTES


INTERACTIVE = sys.stdin.isatty() and sys.stdout.isatty()


def display(text):
    return "".join(c if c.isprintable() or c == "\n" else " " for c in text)


def emit(event, **values):
    if not INTERACTIVE:
        print(json.dumps(dict(event=event, **values), ensure_ascii=True), flush=True)
    elif event == "ready":
        print("Offline", values["backend"].upper(), "ready. Enter a prompt. Ctrl+C stops generation. /quit exits.")
    elif event == "accepted":
        print("Nanshe (preview)> ", end="", flush=True)
    elif event == "preview":
        print(display(values["text"]), end="", flush=True)
    elif event == "terminal":
        print()
        if values["committed"]:
            print("Saved. Restart with --pin", values["pin"])
        else:
            print("Not saved. Outcome", values["outcome"], "stop", values["stop"])
    else:
        print(event, values, flush=True)


def pair():
    a, b = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
    for s in (a, b):
        s.setsockopt(socket.SOL_SOCKET, socket.SO_PASSCRED, 1)
    return a, b


class Request(Client):
    def __init__(self, session, channel):
        self.owner = session
        self.generation_ms = session.generation_ms
        self.preview = b""
        super().__init__(session.peer, key=session.key, model=session.model,
                         connection=(session.proc, channel))

    def saved(self):
        if self.owner.port:
            return self.owner.port.saved(self.path)
        return super().saved()

    def record(self):
        if not self.owner.port:
            return super().record()
        self.remaining()
        return self.s.io(b"B", self.s.timeout) or None

    def service_stop(self):
        if self.ticket and not hasattr(self, "outcome"):
            self.owner.poll_control(self)
            if self.owner.stop and not self.cancels:
                self.cancel()

    def receive(self):
        while True:
            self.remaining()
            self.service_stop()
            if self.owner.port:
                body = self.s.io(b"P", self.s.timeout)
                preview = self.ticket and self.s.io(b"C")
            else:
                wake = getattr(self.owner, "wake", None) if self.ticket else None
                sockets = [self.s, self.owner.control] + ([wake] if wake else [])
                ready = select.select(sockets, [], [], min(.025, self.s.gettimeout()))[0]
                if wake in ready:
                    wake.recv(1)
                body = self.s in ready
                preview = self.ticket and self.owner.control in ready
            self.service_stop()
            if preview:
                self.progress(self.owner.notice(1))
            if body:
                return super().receive()

    def progress(self, data):
        if data[:1] == b"U":
            book = self.owner.book
            row = self.test.codec.decode(self.cid, data[1:], 256).decode("ascii")
            book.event(row)
            client = getattr(self.owner, "client", None)
            if client and client.watch and not book.lost and book.active["operations"]:
                op = book.active["operations"][-1]
                if row.split()[1] in (op["operation"], "result", "call"):
                    client.send("progress", operation=op["operation"], step=op["id"], outcome=op["result"])
            return
        if data[:1] == b"R":
            state = self.test.codec.decode(self.cid, data[1:], 64).decode("ascii")
            check(state in ("offline", "disabled", "invalid_state", "unavailable", "searching",
                            "reading", "runner_stopped", "cancelled", "no_evidence", "error", "invalid_result", "cited"))
            self.owner.event("research", state_name=state)
            return
        check(data[:1] == b"P")
        prefix = self.test.codec.decode(self.cid, data[1:], self.cap)
        check(prefix.startswith(self.preview) and len(prefix) > len(self.preview))
        delta = prefix[len(self.preview):].decode()
        self.preview = prefix
        if self.owner.stop_on_preview:
            self.owner.stop_on_preview = False
            self.owner.stop = True
        self.owner.event("preview", ticket=self.ticket, text=delta)

    def finish(self, code=0):
        check(code == 0)
        self.s.close()
        until = time.monotonic() + 10
        while True:
            data = self.owner.notice(until - time.monotonic())
            if data[:1] == b"D":
                serial, unloads = struct.unpack("<QQ", data[1:17])
                if len(data) > 17:
                    rows = self.test.codec.decode(self.cid, data[17:], 4096).decode("ascii")
                    self.owner.book.reconcile(rows)
                check(serial and not unloads and self.owner.serial in (None, serial))
                self.owner.serial = serial
                if self.owner.port:
                    self.owner.port.io(b"D")
                return
            self.progress(data)


class Session:
    def __init__(self, args):
        self.key, self.model = args.key, args.model
        self.book = Accounting(self.key, self.client.epoch if hasattr(self, "client") else secrets.token_hex(16),
                               args.profile)
        self.generation_ms = getattr(args, "generation_ms", None)
        if self.generation_ms:
            self.book.meta["longform"] = dict(contract="nanshe.longform/1", context=args.context,
                                               output=args.tokens, generation_ms=self.generation_ms)
        self.layers = getattr(args, "gpu_layers", 0)
        if self.layers:
            self.book.meta.update(backend="cuda", requested_layers=self.layers, pci_key=args.cuda_key)
        self.serial, self.stop = None, False
        self.peer = Tests(args.store, args.endpoint, Codec())
        self.peer.pins[self.key] = args.pin
        self.port = None
        if os.name == "nt":
            from win_resident import WindowsPort
            self.proc = self.port = WindowsPort(args)
            self.channels = [self.port] * 16
            return
        self.control, child = pair()
        self.channels, ends = zip(*(pair() for _ in range(16)))
        fds = tuple(x.fileno() for x in ends)
        launch = "--resident-switch" if getattr(args, "transition", False) else "--resident"
        argv = [args.endpoint, launch, args.store, args.key, args.pin, "chat", "offline",
                args.profile, args.model, ",".join(map(str, fds)), "--startup-v1",
                "--threads=" + str(args.threads), "--tokens=" + str(args.tokens)]
        if not args.tokens:
            argv.pop()  # use the engine's adaptive generation policy
        if self.generation_ms:
            argv.extend(["--context=" + str(args.context), "--generation-ms=" + str(self.generation_ms)])
        if self.layers:
            argv.extend(["--gpu-layers=" + str(self.layers), "--cuda-key=" + str(args.cuda_key)])
            if args.pool_vram_mib:
                argv.append("--pool-vram-mib=" + str(args.pool_vram_mib))
        if args.pool_mib:
            argv += ["--pool-mib=" + str(args.pool_mib), "--pool-wait-ms=5000"]
        try:
            self.proc = subprocess.Popen(argv, stdin=child, pass_fds=fds, start_new_session=True,
                                         stderr=subprocess.DEVNULL if INTERACTIVE else None)
        finally:
            for sock in (*ends, child):
                sock.close()
        self.credentials = [(socket.SOL_SOCKET, socket.SCM_CREDENTIALS,
                             struct.pack("3i", self.proc.pid, os.getuid(), os.getgid()))]

    def notice(self, timeout):
        check(timeout > 0)
        if self.port:
            return self.port.io(b"R", timeout)
        self.control.settimeout(timeout)
        data, credentials, flags, _ = self.control.recvmsg(1 + 74 + BODY_BYTES, socket.CMSG_SPACE(12))
        check(data and not (flags & (socket.MSG_TRUNC | socket.MSG_CTRUNC)) and credentials == self.credentials)
        return data

    def command(self, op):
        if op == b"N":
            mask = getattr(self, "permissions", 0)
            data = op + bytes([32 | (mask & 31)])
            if mask >> 5:
                data += bytes([mask >> 5])
            if self.port:
                self.port.io(b"M", data=data)
            else:
                check(self.control.send(data) == len(data))
            return
        if self.port:
            self.port.io(op)
        else:
            check(self.control.send(op) == 1)

    def prompt_line(self):
        # Windows select() accepts sockets only. Read one bounded line at
        # a time, without holding a buffered stdin lock across idle yield.
        lines = queue.Queue(1)

        def read():
            try:
                if self.port and sys.stdin.isatty():
                    from win_resident import console_line
                    lines.put(console_line())
                    return
                raw = bytearray()
                while len(raw) <= (PROMPT_BYTES + 26):
                    part = os.read(0, 1)
                    if not part or part == b"\n":
                        break
                    raw.extend(part)
                lines.put(raw)
            except (OSError, UnicodeError) as error:
                lines.put(error)

        threading.Thread(target=read, daemon=True).start()
        # The live endpoint owns idle policy. Keep watching the peer and input.
        while True:
            pending = self.port.io(b"C") if self.port else select.select([self.control], [], [], 0)[0]
            if pending:
                check(self.notice(1) == b"Y")
                if self.port:
                    self.command(b"Q")
                emit("yielded")
                return None
            try:
                raw = lines.get(timeout=.025)
            except queue.Empty:
                continue
            if isinstance(raw, (OSError, UnicodeError)):
                raise raw
            check(len(raw) <= (PROMPT_BYTES + 26))
            return raw.decode().rstrip("\r")

    display_terminal = INTERACTIVE

    def event(self, name, **values):
        emit(name, **values)

    def poll_control(self, request):
        pass

    def negotiated(self, request):
        pass

    def settling(self, request):
        pass

    def exchange(self, channel, prompt):
        self.book.start(self.client.active if hasattr(self, "client") else len(self.book.turns)+1)
        request = Request(self, channel)
        self.command(b"N")
        request.start(BODY_BYTES, PROMPT_BYTES)
        self.book.active["correlation"] = str(request.cid)
        self.negotiated(request)
        request.prompt(prompt)
        if request.ticket:
            self.book.active["ticket"] = str(request.ticket)
            self.event("accepted", ticket=request.ticket, correlation=request.cid)
            request.result()
        if request.outcome == 1:
            check(request.body.startswith(request.preview))
        validate_backend(request.final[3], request.outcome, self.layers)
        self.settling(request)
        request.ack()
        if request.outcome == 1:
            check(request.body.startswith(request.preview))
        if self.display_terminal and request.body.startswith(request.preview):
            print(display(request.body[len(request.preview):].decode()), end="")
        self.book.finish(OUTCOMES[request.outcome], request.outcome == 1, self.serial)
        self.event("terminal", ticket=request.ticket, outcome=request.outcome, stop=request.final[1],
             cancel_acks=getattr(request, "acks", []), text=request.body.decode(),
             committed=request.outcome == 1, pin=self.peer.pins[self.key], load_serial=self.serial,
             unloads=0)

    def run(self):
        check(self.notice(125) == b"\0")
        emit("ready", pid=self.proc.pid, key=self.key, backend=self.book.meta["backend"], turns=16)
        channels = iter(self.channels)
        while len(self.book.turns) < len(self.channels):
            if INTERACTIVE:
                print("You> ", end="", flush=True)
            line = self.prompt_line()
            if line is None:
                return
            if not line or line == "/quit":
                break
            if line == "/idle" or line.startswith("/idle "):
                try:
                    print(json.dumps(resident_idle.configure(line.split()[1:])), flush=True)
                except (OSError, ValueError):
                    emit("idle_refused")
                continue
            if line in ("/status", "status"):
                print(json.dumps(dict(self.book.status(True), idle=resident_idle.status())), flush=True)
                continue
            if line in ("diag", "/diag") or line.startswith(("diag ", "/diag ")):
                parts = line.split()
                key = str(len(self.book.turns)) if len(parts) == 1 else parts[-1]
                value = self.book.detail(int(key)) if re.fullmatch("[0-9]{1,2}", key) and int(key) in self.book.turns else {"error":"unknown_turn"}
                print(json.dumps(value), flush=True)
                continue
            self.stop = line.startswith("/cancel ")
            self.stop_on_preview = line.startswith("/preview-stop ")
            prompt = line[8:] if self.stop else line[14:] if self.stop_on_preview else line
            check(0 < len(prompt.encode()) <= PROMPT_BYTES)
            self.exchange(next(channels), prompt)
        else:
            emit("session_limit", reason="channel_limit", pin=self.peer.pins[self.key])
            return
        self.command(b"Q")

    def close(self):
        if self.port:
            return self.port.retire()
        self.control.close()
        for channel in self.channels:
            channel.close()
        return self.proc.wait(timeout=12)


def validate_backend(backend, outcome, layers):
    check(backend == (2 if layers else 1) or (backend == 3 and outcome != 1))


def device_key(pci):
    m = re.fullmatch(r"(?:0000)?([0-9a-fA-F]{4}):([0-9a-fA-F]{2}):([01][0-9a-fA-F])[.]([0-7])", pci)
    check(m)
    domain, bus, device, function = (int(v, 16) for v in m.groups())
    key = 1 + (domain << 16 | bus << 8 | device << 3 | function)
    check(key < 2**32)
    return key


def device_options(p):
    p.add_argument("--gpu-layers", type=int, default=0)
    p.add_argument("--cuda-pci", help="required physical PCI address for positive offload")
    p.add_argument("--pool-vram-mib", type=int)


def arguments(*, catalog=False):
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("endpoint", type=Path)
    p.add_argument("store", type=Path)
    p.add_argument("key")
    p.add_argument("profile", choices=["granite", "qwen4"])
    p.add_argument("model", type=Path)
    p.add_argument("--pin", default="new")
    p.add_argument("--threads", type=int, default=2)
    def decimal(value):
        if not re.fullmatch("0|[1-9][0-9]{0,6}", value):
            raise argparse.ArgumentTypeError("expected canonical unsigned decimal")
        return int(value)
    p.add_argument("--tokens", type=decimal)
    p.add_argument("--context", type=decimal, default=2048)
    p.add_argument("--generation-ms", type=decimal, help="opt into resident long-form limits (1000..3600000)")
    p.add_argument("--pool-mib", type=int)
    device_options(p)
    if catalog:
        p.add_argument("--catalog", type=Path)
    args = p.parse_args()
    check(re.fullmatch("[a-f0-9]{32}", args.key) and int(args.key, 16))
    check(args.pin == "new" or re.fullmatch("[a-f0-9]{64}", args.pin))
    check(args.pool_mib is None or 0 < args.pool_mib < 2**32)
    if args.tokens is None:
        args.tokens = 0 if args.generation_ms is not None else 128
    check(1 <= args.threads <= 4)
    if args.generation_ms is not None:
        check(1000 <= args.generation_ms <= 3600000 and 0 <= args.tokens <= 8192)
        check(256 <= args.context <= 16384 and args.context % 256 == 0)
    else:
        check(args.context == 2048 and 0 <= args.tokens <= 2048)
    check(0 <= args.gpu_layers <= 128 and bool(args.gpu_layers) == (args.cuda_pci is not None))
    check(args.pool_vram_mib is None or (args.gpu_layers and 0 < args.pool_vram_mib < 2**32))
    check(not args.gpu_layers or not getattr(args, "catalog", None))
    args.cuda_key = device_key(args.cuda_pci) if args.gpu_layers else 0
    if os.name != "nt":
        args.store.mkdir(mode=0o700, exist_ok=True)
    return args


def main():
    session = Session(arguments())
    signal.signal(signal.SIGINT, lambda *_: setattr(session, "stop", True))
    if os.name == "nt":
        signal.signal(signal.SIGBREAK, lambda *_: setattr(session, "stop", True))
    try:
        session.run()
    finally:
        status = session.close()
        if status:
            emit("error", code=status, reason=STARTUP_CODES.get(status, "endpoint_failed"))
    check(status == 0)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, RuntimeError, subprocess.TimeoutExpired, struct.error) as error:
        emit("blocked", reason=str(error) if type(error) is RuntimeError else type(error).__name__)
        sys.exit(2)
