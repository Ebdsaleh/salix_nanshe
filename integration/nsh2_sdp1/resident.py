"""Linux local operator client. One model, fresh NSH2 connection per prompt."""
import argparse
import json
import os
from pathlib import Path
import re
import select
import signal
import socket
import struct
import subprocess
import sys
import time
from witness import Client, Tests, Codec, check, STARTUP_CODES


INTERACTIVE = sys.stdin.isatty() and sys.stdout.isatty()


def display(text):
    return "".join(c if c.isprintable() or c == "\n" else " " for c in text)


def emit(event, **values):
    if not INTERACTIVE:
        print(json.dumps(dict(event=event, **values), ensure_ascii=True), flush=True)
    elif event == "ready":
        print("Offline CPU ready. Enter a prompt. Ctrl+C stops generation. /quit exits.")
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
        self.preview = b""
        super().__init__(session.peer, key=session.key, model=session.model,
                         connection=(session.proc, channel))

    def receive(self):
        while True:
            self.remaining()
            ready = select.select([self.s, self.owner.control], [], [], min(.025, self.s.gettimeout()))[0]
            if self.owner.stop and self.ticket and not self.cancels and not hasattr(self, "outcome"):
                self.cancel()
            if self.owner.control in ready and self.ticket:
                self.progress(self.owner.notice(1))
            if self.s in ready:
                return super().receive()

    def progress(self, data):
        check(data[:1] == b"P")
        prefix = self.test.codec.decode(self.cid, data[1:], self.cap)
        check(prefix.startswith(self.preview) and len(prefix) > len(self.preview))
        delta = prefix[len(self.preview):].decode()
        self.preview = prefix
        emit("preview", ticket=self.ticket, text=delta)

    def finish(self, code=0):
        check(code == 0)
        self.s.close()
        until = time.monotonic() + 10
        while True:
            data = self.owner.notice(until - time.monotonic())
            if data[:1] == b"D":
                serial, unloads = struct.unpack("<QQ", data[1:])
                check(serial and not unloads and self.owner.serial in (None, serial))
                self.owner.serial = serial
                return
            self.progress(data)


class Session:
    def __init__(self, args):
        self.key, self.model = args.key, args.model
        self.serial, self.stop = None, False
        self.peer = Tests(args.store, args.endpoint, Codec())
        self.peer.pins[self.key] = args.pin
        self.control, child = pair()
        self.channels, ends = zip(*(pair() for _ in range(16)))
        fds = tuple(x.fileno() for x in ends)
        argv = [args.endpoint, "--resident", args.store, args.key, args.pin, "chat", "offline",
                args.profile, args.model, ",".join(map(str, fds)), "--startup-v1",
                "--threads=" + str(args.threads), "--tokens=" + str(args.tokens)]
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
        self.control.settimeout(timeout)
        data, credentials, flags, _ = self.control.recvmsg(16600, socket.CMSG_SPACE(12))
        check(data and not (flags & (socket.MSG_TRUNC | socket.MSG_CTRUNC)) and credentials == self.credentials)
        return data

    def run(self):
        check(self.notice(125) == b"\0")
        emit("ready", pid=self.proc.pid, key=self.key, backend="cpu", turns=16)
        for channel in self.channels:
            if INTERACTIVE:
                print("You> ", end="", flush=True)
            # Bound partial lines too. A waiting controller can reclaim idle capacity.
            raw = bytearray()
            until = time.monotonic() + 59
            while len(raw) <= 1050:
                ready = select.select([sys.stdin, self.control], [], [], max(0, until - time.monotonic()))[0]
                if self.control in ready:
                    check(self.notice(1) == b"Y")
                    emit("yielded")
                    return
                if not ready:
                    self.control.send(b"Q")
                    emit("idle_timeout")
                    return
                part = os.read(0, 1)
                if not part or part == b"\n":
                    break
                raw.extend(part)
            check(len(raw) <= 1050)
            line = raw.decode().rstrip("\r")
            if not line or line == "/quit":
                break
            self.stop = line.startswith("/cancel ")
            prompt = line[8:] if self.stop else line
            check(0 < len(prompt.encode()) <= 1024)
            request = Request(self, channel)
            check(self.control.send(b"N") == 1)
            request.start()
            request.prompt(prompt)
            if request.ticket:
                emit("accepted", ticket=request.ticket, correlation=request.cid)
                request.result()
            if request.outcome == 1:
                check(request.body.startswith(request.preview))
            request.ack()
            if request.outcome == 1:
                check(request.body.startswith(request.preview))
            if INTERACTIVE and request.body.startswith(request.preview):
                print(display(request.body[len(request.preview):].decode()), end="")
            emit("terminal", ticket=request.ticket, outcome=request.outcome, stop=request.final[1],
                 cancel_acks=getattr(request, "acks", []), text=request.body.decode(),
                 committed=request.outcome == 1, pin=self.peer.pins[self.key], load_serial=self.serial,
                 unloads=0)
        else:
            return
        self.control.send(b"Q")

    def close(self):
        self.control.close()
        for channel in self.channels:
            channel.close()
        return self.proc.wait(timeout=12)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("endpoint", type=Path)
    p.add_argument("store", type=Path)
    p.add_argument("key")
    p.add_argument("profile", choices=["granite", "qwen4"])
    p.add_argument("model", type=Path)
    p.add_argument("--pin", default="new")
    p.add_argument("--threads", type=int, default=2)
    p.add_argument("--tokens", type=int, default=128)
    p.add_argument("--pool-mib", type=int)
    args = p.parse_args()
    check(re.fullmatch("[a-f0-9]{32}", args.key) and int(args.key, 16))
    check(args.pin == "new" or re.fullmatch("[a-f0-9]{64}", args.pin))
    check(args.pool_mib is None or args.pool_mib > 0)
    args.store.mkdir(mode=0o700, exist_ok=True)
    session = Session(args)
    signal.signal(signal.SIGINT, lambda *_: setattr(session, "stop", True))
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
        emit("blocked", reason=type(error).__name__)
        sys.exit(2)
