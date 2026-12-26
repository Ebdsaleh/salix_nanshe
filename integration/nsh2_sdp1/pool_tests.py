"""Independent Linux controllers with real, local, untrained llama.cpp CPU models."""

import json
import os
import select
import socket
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

from tiny_model import write
from witness import A, Client, Codec, StartupFailure, Tests, frame

EXE = Path(sys.argv[1]).resolve()
MIB = 1 << 20


def snapshot():
    obj = json.loads(subprocess.check_output([EXE, "--describe-pool"], timeout=5))
    if obj["contract"] != "nanshe.pool/1":
        raise ValueError("pool contract")
    return obj


def hold():
    root = Path(sys.argv[3])
    if sys.argv[2] == "race":
        print("ready", flush=True)
        if sys.stdin.readline().strip() != "go":
            raise RuntimeError("barrier")
    peer = Tests(root, str(EXE), Codec())
    child = Client(
        peer,
        model=root / "fixture.gguf",
        settings=["--threads=1", *sys.argv[4:]],
        supervised=True,
        report=True,
    )
    try:
        child.start()
        print("held", flush=True)
        command = sys.stdin.readline().strip()
        if command == "orphan":
            os._exit(43)
        if command == "crash":
            child.proc.kill()
            child.finish(-9)
        else:
            child.prompt("first")
            if child.result() != 1:
                raise ValueError("completion")
            child.ack()
    except StartupFailure as failure:
        if sys.argv[2] != "race" or failure.reason != "ram_reservation":
            raise
        print("refused", flush=True)
    finally:
        child.close()


class Controllers(unittest.TestCase):
    def setUp(self):
        self.assertEqual(snapshot()["active"], 0)
        tmp = tempfile.TemporaryDirectory(prefix="pool scenarios ")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.model = self.root / "fixture.gguf"
        write(self.model, "granite")
        self.peer = Tests(self.root, str(EXE), Codec())
        self.saved = self.root / (A + ".sdp")
        self.addCleanup(self.empty)

    def empty(self):
        for _ in range(40):
            if not snapshot()["active"]:
                return
            time.sleep(0.05)
        self.fail("slot not retired")

    def launch(self, *args, racer=None):
        root = self.root / ("independent" if racer is None else f"peer{racer}")
        root.mkdir(mode=0o700)
        write(root / self.model.name, "granite")
        proc = subprocess.Popen(
            [sys.executable, "-B", __file__, EXE, "hold" if racer is None else "race", root, *args],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            text=True,
        )

        def cleanup():
            if proc.poll() is None:
                proc.kill()
            proc.communicate(timeout=5)

        self.addCleanup(cleanup)
        self.assertTrue(select.select([proc.stdout], [], [], 8)[0])
        self.assertEqual(proc.stdout.readline().strip(), "held" if racer is None else "ready")
        return proc

    def close(self, proc, command="settle"):
        proc.communicate(command + "\n", timeout=8)
        self.assertEqual(proc.returncode, 43 if command == "orphan" else 0)

    def child(self, *options):
        c = Client(
            self.peer, model=self.model, settings=["--threads=1", *options], supervised=True, report=True
        )
        self.addCleanup(c.close)
        c.start()
        return c

    def complete(self, *args):
        c = self.child(*args)
        c.prompt("continuation")
        self.assertEqual(c.result(), 1)
        c.ack()
        self.assertEqual(c.resources["contract"], "nanshe.resources/1")
        return self.saved.read_bytes()

    def refuse(self, *args):
        with self.assertRaises(StartupFailure) as error:
            self.child(*args)
        self.assertEqual(error.exception.reason, "ram_reservation")

    def test_synchronized_contenders(self):
        # Four independent launchers cross a barrier with room for a single lease.
        rivals = [self.launch("--pool-mib=96", racer=i) for i in range(4)]
        for p in rivals:
            p.stdin.write("go\n")
            p.stdin.flush()
        replies = []
        for p in rivals:
            self.assertTrue(select.select([p.stdout], [], [], 6)[0])
            replies.append(p.stdout.readline().strip())
        self.assertEqual(sorted(replies), ["held", "refused", "refused", "refused"])
        self.assertEqual(snapshot()["active"], 1)
        for p, reply in zip(rivals, replies):
            if reply == "held":
                self.close(p)
            else:
                p.communicate(timeout=5)
                self.assertEqual(p.returncode, 0)
        self.empty()
        self.complete("--pool-mib=96")

    def test_active_cap_and_durable_recovery(self):
        prior = self.complete()
        p = self.launch("--pool-mib=96")
        for _ in range(4):
            self.refuse("--pool-mib=512")
            self.assertEqual(self.saved.read_bytes(), prior)
        self.assertEqual(snapshot()["active"], 1)
        self.close(p)
        self.assertNotEqual(self.complete("--pool-mib=96"), prior)

    def test_simultaneous_and_isolated(self):
        p = self.launch("--pool-mib=196")
        c = self.child("--pool-mib=180")
        sample = snapshot()
        self.assertEqual(sample["active"], 2)
        self.assertEqual(sample["ram_cap_bytes"], 180 * MIB)
        self.assertGreater(sample["rss_sample_bytes"], 0)
        self.assertGreaterEqual(sample["ram_reserved_bytes"], 128 * MIB)
        self.assertIsNone(sample["device_buffer_bytes"])
        print("POOL " + json.dumps(sample, sort_keys=True))
        c.prompt("session two")
        self.assertEqual(c.result(), 1)
        c.ack()
        self.assertEqual(snapshot()["active"], 1)
        self.close(p)
        self.assertNotEqual(
            self.saved.read_bytes(), (self.root / "independent" / self.saved.name).read_bytes()
        )

    def test_worker_crash_releases_kernel_lock(self):
        p = self.launch("--pool-mib=96")
        self.refuse()
        self.close(p, "crash")
        self.empty()
        self.complete("--pool-mib=96")

    def test_controller_crash_retires(self):
        p = self.launch("--pool-mib=96")
        self.close(p, "orphan")
        self.empty()
        self.assertFalse((self.root / "independent" / self.saved.name).exists())
        self.complete()

    def test_expired_but_live_remains_charged(self):
        p = self.launch("--pool-mib=96", "--lease-ms=800")
        time.sleep(1)
        self.assertEqual(snapshot()["expired"], 1)
        self.refuse()
        self.close(p, "crash")
        self.complete()

    def test_post_admission_expiry_preserves_history(self):
        first = self.complete()
        c = self.child("--lease-ms=800")
        time.sleep(1)
        c.prompt("refuse")
        self.assertEqual(c.result(), 4)
        self.assertEqual(c.final[1], 9)
        c.ack()
        self.assertEqual(c.resources["limit"], "buffer_budget")
        self.assertEqual(self.saved.read_bytes(), first)
        self.assertNotEqual(first, self.complete())

    def test_expired_during_receipt(self):
        c = self.child("--lease-ms=800")
        c.prompt("uncertain")
        self.assertEqual(c.result(), 1)
        time.sleep(1)
        c.send(frame(6, 2, 1))
        c.s.shutdown(socket.SHUT_WR)
        c.finish(2)
        self.assertFalse(self.saved.exists())
        self.complete()

    def test_cancellation_with_other_controller_held(self):
        p = self.launch("--pool-mib=192")
        repeat = self.root / "repeat.gguf"
        write(repeat, "granite", repeat=True)
        for _ in range(3):
            with self.subTest():
                c = Client(
                    self.peer,
                    model=repeat,
                    settings=["--threads=1", "--tokens=512"],
                    supervised=True,
                    report=True,
                )
                self.addCleanup(c.close)
                c.start()
                c.prompt("a" * 900)
                c.cancel()
                self.assertEqual(c.result(), 5)
                self.assertTrue(c.acks)
                c.ack()
                self.assertEqual(snapshot()["active"], 1)
                self.assertFalse(self.saved.exists())
        self.close(p)
        self.complete()


if __name__ == "__main__":
    if sys.argv[2:3] in (["hold"], ["race"]):
        hold()
    else:
        unittest.main(argv=[sys.argv[0]], verbosity=2)
