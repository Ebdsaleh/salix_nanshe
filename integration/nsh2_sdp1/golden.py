"""Deterministic interchange bytes, independent of real process credentials and entropy."""

import json
import struct
import sys
from pathlib import Path

from witness import check, digest, frame, packet, validate_final


def vectors():
    caps = struct.pack("<III", 16384, 1024, 48)
    session = bytes(range(32)) + struct.pack("<QII", 7, 123, 0)
    conversation = "1" * 32
    cid = int.from_bytes(digest(session[:32] + conversation.encode() + b"\x00")[:8], "little")
    ticket = 9
    body = b"Fixture: hello"
    accepted = struct.pack("<QII", ticket, 0, 1)
    final = struct.pack(
        "<4B9IQ32s", 1, 1, 1, 4, 19, 15, 14, 14, 32768, 14, 1, 0, 0, ticket, digest(body)
    )
    cancelled = struct.pack("<4B9IQ32s", 5, 8, 2, 4, 19, 0, 0, 0, 32768, 0, 1, 0, 1, ticket, digest(b""))
    check(validate_final(final, ticket, body, False, True) == 1)
    check(validate_final(cancelled, ticket, b"", True, True) == 5)
    frames = {
        "hello": frame(1, 1, 0, caps),
        "caps": frame(2, 1, 0, caps),
        "session": frame(8, 1, 1, session),
        "prompt": frame(3, 2, 0, packet(cid, b"hello")),
        "accepted": frame(9, 2, 0, accepted),
        "body": frame(4, 2, 1, packet(cid, body)),
        "final": frame(5, 2, 2, final),
        "ack": frame(6, 2, 1),
        "cancel": frame(7, 2, 1, session[16:32] + struct.pack("<Q", ticket)),
        "cancel_ack": frame(10, 2, 1, struct.pack("<HBBI", 1, 2, 0, 1)),
        "cancelled_final": frame(5, 2, 2, cancelled),
        "cancelled_ack": frame(6, 2, 2),
    }
    return (
        json.dumps(
            {
                "conversation": conversation,
                "correlation_le_hex": cid.to_bytes(8, "little").hex(),
                "frames": {k: v.hex() for k, v in frames.items()},
            },
            indent=2,
        )
        + "\n"
    )


if __name__ == "__main__":
    if sys.argv[1:] == ["--check"]:
        check(Path(__file__).with_name("golden.json").read_text() == vectors())
        print("PASS complete and cancelled wire vectors")
    else:
        sys.stdout.write(vectors())
