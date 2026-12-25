"""B03. Exercise the actual endpoint with freshly pinned, internally contradictory history."""

import struct
import sys
import tempfile
from pathlib import Path

from witness import Client, Codec, Tests, check, digest, frame, packet


def history(exe, root):
    fixture = Tests(root, exe, Codec())
    first = fixture.exchange("retained 732")
    saved = first.path.read_bytes()
    first.path.unlink()
    content = bytearray(saved[88:])
    # CTX1 header (38), correlation (8), receipt sequence (1), then Final (80).
    check(content[46] == 1 and content[47] == 1 and content[83] == 0)
    content[83] = 1  # Cancel recorded with an Ack sequence that excludes any Cancel.
    invalid = packet(first.cid, content, b"application/octet-stream", 2)
    c = Client(fixture, expected="supply:" + digest(invalid).hex())
    c.start()
    c.supply(invalid)
    try:
        c.send(frame(3, 2, 0, packet(c.cid, b"recall")))
        reply = c.receive()
    except ConnectionError:
        reply = None
    finally:
        c.finish()
    check(not c.path.exists())
    if reply is not None:
        raise AssertionError(f"contradictory receipt admitted, reply type {reply[0]}")
    print("PASS rejected inconsistent CancelRecorded and Ack before acceptance")
    fixture.pins.clear()
    good = Client(fixture, expected="supply:" + digest(saved).hex())
    good.start()
    good.supply(saved)
    good.prompt("recall")
    check(good.result() == 1 and b"retained 732" in good.body)
    good.ack()
    print("PASS original matching committed context resumes")


def controls(exe, root):
    for fault in ("mask", "zero", "sequence", "trailing", "direction"):
        c = Client(Tests(root, exe, Codec()))
        c.connect()
        c.send(
            frame(
                1,
                2 if fault == "direction" else 1,
                int(fault == "sequence"),
                struct.pack(
                    "<III",
                    16384,
                    0 if fault == "zero" else 1024,
                    0x10 if fault == "mask" else 0x30,
                ),
            )
            + (b"x" if fault == "trailing" else b"")
        )
        check(c.record() is None)
        c.finish()
        print("PASS rejected Hello", fault)
    for fault in (
        "nonce",
        "ticket",
        "sequence",
        "wrong-request",
        "duplicate",
        "postseal-nine",
        "missing-end",
        "bad-ack",
    ):
        c = Client(Tests(root, exe, Codec()))
        c.start()
        if fault in ("postseal-nine", "missing-end", "bad-ack"):
            c.prompt("final")
            check(c.result() == 1)
            if fault == "postseal-nine":
                for _ in range(9):
                    c.cancel()
            else:
                c.send(frame(6, 2, 2 if fault == "bad-ack" else 1))
                if fault == "missing-end":
                    c.send(frame(6, 2, 2))
        else:
            c.prompt("slow")
            nonce = bytearray(c.nonce)
            nonce[0] ^= int(fault == "nonce")
            cancel = frame(
                7,
                1 if fault == "wrong-request" else 2,
                2 if fault == "sequence" else 1,
                nonce + struct.pack("<Q", c.ticket + int(fault == "ticket")),
            )
            c.send(cancel)
            if fault == "duplicate":
                c.send(cancel)
        check(c.proc.wait(timeout=6) == 2 and not c.path.exists())
        c.finish()
        print("PASS rejected", fault, "without publication")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as directory:
        history(sys.argv[1], Path(directory))
    with tempfile.TemporaryDirectory() as directory:
        controls(sys.argv[1], Path(directory))
