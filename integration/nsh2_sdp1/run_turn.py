"""One local operator turn using the interoperability controller, never a daemon."""

import argparse
import json
import re
import signal
import struct
import subprocess
import sys
import time
from pathlib import Path

from witness import (
    Client,
    Codec,
    StartupFailure,
    Tests,
    check,
    digest,
    read_saved,
    snapshot_rows,
)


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
    backend.add_argument("--qwen4", type=Path, help="local GGUF using the Qwen4 profile")
    parser.add_argument(
        "--context-file", type=Path, help="acknowledged snapshot for an empty private store"
    )
    parser.add_argument("--scripted", action="store_true", help="fixture research only, no network")
    parser.add_argument(
        "--resources", action="store_true", help="include local resource measurements in the result"
    )
    for name in (
        "threads",
        "tokens",
        "model-mib",
        "gpu-layers",
        "load-ms",
        "ram-mib",
        "context",
        "rss-mib",
        "vram-mib",
        "pool-mib",
        "pool-wait-ms",
        "pool-vram-mib",
        "lease-ms",
    ):
        parser.add_argument("--" + name)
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
    if args.scripted and (not args.fixture or route == "chat"):
        parser.error("scripted research needs fixture and an explicit research route")
    if args.fixture and route != "chat" and not args.scripted:
        parser.error("fixture research requires --scripted")
    if not re.fullmatch("[0-9a-f]{32}", args.conversation) or args.conversation == "0" * 32:
        parser.error("invalid conversation key")
    if args.expected != "new" and not re.fullmatch("[0-9a-f]{64}", args.expected):
        parser.error("expected new or a full acknowledged digest")
    if args.fixture and args.resources:
        parser.error("resource measurements require a model")
    if (args.vram_mib or args.pool_vram_mib) and args.gpu_layers in (None, "0"):
        parser.error("VRAM limit requires GPU layers")
    settings = []
    for field, lo, hi in (
        ("context", 256, 2048),
        ("pool_mib", 1, 4294967295),
        ("pool_vram_mib", 1, 4294967295),
        ("pool_wait_ms", 1, 5000),
        ("lease_ms", 250, 30000),
        ("rss_mib", 1, 4294967295),
        ("vram_mib", 1, 4294967295),
        ("threads", 1, 4),
        ("tokens", 1, 2048),
        ("gpu_layers", 0, 128),
        ("ram_mib", 1, 4294967295),
        ("load_ms", 1, 120000),
        ("model_mib", 1, 4294967295),
    ):
        value = getattr(args, field)
        if value is None:
            continue
        if (
            (args.fixture and field != "tokens")
            or not re.fullmatch("0|[1-9][0-9]{0,9}", value)
            or not lo <= int(value) <= hi
            or (field == "context" and int(value) % 256)
        ):
            parser.error("invalid operator limit " + field)
        settings.append("--" + field.replace("_", "-") + "=" + value)
    snapshot = None
    if args.context_file:
        snapshot = read_saved(args.context_file)
        check(digest(snapshot).hex() == args.expected)
        snapshot_rows(snapshot, args.conversation, args.fixture)

    def read(raw, limit=1024):
        raw = raw.removesuffix(b"\n").removesuffix(b"\r")
        check(0 < len(raw) <= limit)
        return raw.decode("utf-8")

    url = read(sys.stdin.buffer.readline(1027)) if args.page else ""
    user = read(sys.stdin.buffer.read(4085), 4082)
    peer = Tests(args.private_store, str(args.endpoint.absolute()), Codec(args.codec))
    click = None

    def latch(*unused):
        nonlocal click
        if click is None:
            click = time.monotonic()

    signal.signal(signal.SIGINT, latch)
    c = None
    profile = "qwen4" if args.qwen4 else "granite"
    try:
        c = Client(
            peer,
            key=args.conversation,
            route=route,
            expected=("supply:" if snapshot else "") + args.expected,
            model=args.granite or args.qwen4,
            profile=profile,
            settings=settings,
            supervised=True,
            report=args.resources,
            stop=lambda: click is not None,
            network="offline" if route == "chat" else "scripted" if args.scripted else "online",
        )
        c.start(65536, 4082)
        if click is not None:
            sys.exit("Stopped before sending a prompt")
        if snapshot:
            c.supply(snapshot)
        c.prompt(user, url)
        if c.ticket:
            c.result(lambda: click)
        c.ack()
        print(
            json.dumps(
                {
                    "outcome": ("", "completed", "partial", "refused", "failed", "cancelled")[c.outcome],
                    "contract": "nanshe.nsh2-sdp1/1",
                    "ticket": c.ticket,
                    "correlation": f"{c.cid:016x}",
                    "ack_sequence": c.cancels + 1,
                    "cancel_acks": getattr(c, "acks", []),
                    "receipt": "committed" if c.outcome == 1 else "retired",
                    "flags": c.final[36],
                    "check": c.final[2],
                    "tokens": dict(
                        zip(("sampled", "accepted", "emitted"), struct.unpack_from("<III", c.final, 8))
                    ),
                    "stop": c.final[1],
                    "backend": c.final[3],
                    "diagnostic": c.final[32],
                    "source": c.source.decode(),
                    "answer": c.body.decode(),
                    **({"resources": c.resources} if args.resources else {}),
                    "next_pin": peer.pins.get(c.key, args.expected),
                }
            )
        )
        return 0 if c.outcome == 1 else 3
    except StartupFailure as failure:
        print(
            json.dumps(
                {
                    "contract": "nanshe.startup/1",
                    "phase": "startup",
                    "profile": profile,
                    "backend_requested": "cuda" if int(args.gpu_layers or 0) else "cpu",
                    "reason": failure.reason,
                    "trigger": failure.trigger,
                    "process_exit": failure.process_exit,
                    "retired": failure.process_exit is not None,
                    "quarantined": failure.pending,
                    **({"resources": c.resources if c else None} if args.resources else {}),
                    "receipt": "none",
                }
            )
        )
        return 4
    finally:
        if c is not None:
            c.close()


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (struct.error, OSError, ValueError, RuntimeError, TypeError, subprocess.TimeoutExpired):
        sys.exit("Unconfirmed exchange. Check the private store before any new turn.")
