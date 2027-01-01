"""A real parent crash, with independent process retirement and snapshot checks on Linux."""

import ctypes
import os
import sys
import tempfile
import time
from pathlib import Path

from witness import Client, Codec, Tests, check


def observe(root, stage):
    tests = Tests(root, sys.argv[1], Codec())
    before = tests.exchange("committed 732")
    snapshot = before.path.read_bytes()
    parent = os.fork()
    if parent == 0:
        try:
            c = Client(tests)
            c.start()
            c.prompt("slow" if stage == "accepted" else "unacknowledged")
            check(c.ticket)
            if stage == "final":
                check(c.result() == 1 and c.eligible)
            os._exit(71)  # no Ack, no shutdown, no cleanup handlers
        except (ValueError, OSError, RuntimeError):
            os._exit(72)
    check(os.waitpid(parent, 0) == (parent, 71 << 8))
    deadline = time.monotonic() + 12
    while True:
        pid, status = os.waitpid(-1, os.WNOHANG)
        if pid:
            check(os.waitstatus_to_exitcode(status) == 2)
            break
        check(time.monotonic() < deadline)
        time.sleep(0.005)
    check(before.path.read_bytes() == snapshot)
    after = tests.exchange("recall")
    check(
        b"committed 732" in after.body
        and b"unacknowledged" not in after.body
        and b"slow" not in after.body
    )
    print(
        "PASS controller crash after",
        stage,
        "orphan rejected and prior snapshot preserved",
    )


if __name__ == "__main__":
    # PR_SET_CHILD_SUBREAPER applies only to the dedicated test supervisor.
    check(ctypes.CDLL(None).prctl(36, 1, 0, 0, 0) == 0)
    for point in ("accepted", "final"):
        with tempfile.TemporaryDirectory() as directory:
            observe(Path(directory), point)
