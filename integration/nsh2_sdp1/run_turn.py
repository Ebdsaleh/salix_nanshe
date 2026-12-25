"""One local operator turn using the interoperability controller, never a daemon."""

import argparse
import json
import signal
import subprocess
import sys
import time
from pathlib import Path

from witness import Client, Codec, Tests, check


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("endpoint", type=Path)
    parser.add_argument("private_store", type=Path)
    parser.add_argument("conversation", help="32 lowercase hex digits")
    parser.add_argument("expected", help="new or the last acknowledged state digest")
    parser.add_argument("--codec", help="optional peer codec shared library")
    backend = parser.add_mutually_exclusive_group(required=True)
    backend.add_argument("--fixture", action="store_true")
    backend.add_argument("--granite", type=Path, help="local Granite 3.3 Instruct GGUF")
    online = parser.add_mutually_exclusive_group()
    online.add_argument(
        "--search-open-first",
        action="store_true",
        help="send the current question to Wikipedia and read the first page",
    )
    online.add_argument(
        "--page", action="store_true", help="read one HTTPS URL from the first input line"
    )
    args = parser.parse_args()
    route = "page" if args.page else "search-open-first" if args.search_open_first else "chat"
    if args.fixture and route != "chat":
        parser.error("network access needs an explicit model")
    url = sys.stdin.buffer.readline(1026).rstrip(b"\r\n").decode() if args.page else ""
    user = sys.stdin.buffer.read(1026).rstrip(b"\r\n").decode()
    check(0 < len(user.encode()) <= 1024 and len(url.encode()) <= 1024)
    peer = Tests(args.private_store, str(args.endpoint.absolute()), Codec(args.codec))
    c = Client(
        peer,
        key=args.conversation,
        route=route,
        expected=args.expected,
        model=args.granite,
        network="offline" if route == "chat" else "online",
    )
    click = None

    def latch(*unused):
        nonlocal click
        if click is None:
            click = time.monotonic()

    signal.signal(signal.SIGINT, latch)
    try:
        c.start()
        if click is not None:
            sys.exit("Stopped before sending a prompt")
        c.prompt(user, url)
        if c.ticket:
            c.result(lambda: click)
        c.ack()
        print(
            json.dumps(
                {
                    "outcome": ("", "completed", "partial", "refused", "failed", "cancelled")[c.outcome],
                    "stop": c.final[1],
                    "backend": c.final[3],
                    "diagnostic": c.final[32],
                    "source": c.source.decode(),
                    "answer": c.body.decode(),
                    "next_pin": peer.pins.get(c.key, args.expected),
                }
            )
        )
        return 0 if c.outcome == 1 else 3
    finally:
        c.s.close()


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError, RuntimeError, TypeError, subprocess.TimeoutExpired):
        sys.exit("Unconfirmed exchange. Check the private store before any new turn.")
