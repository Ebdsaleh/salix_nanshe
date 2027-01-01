"""Offline tests of the actual local model launcher, loader and process retirement."""

import json
import os
import struct
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

from tiny_model import string, write
from witness import STARTUP_CODES, A, Client, Codec, StartupFailure, Tests

ROOT = Path(__file__).parent
EXE = Path(sys.argv[1]).resolve()
LOADER = Path(sys.argv[2]).resolve() if len(sys.argv) > 2 else None
CAPS = json.loads(subprocess.check_output([EXE, "--describe-service"], timeout=10))


class Lifecycle(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="Offline admission ")
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.store = self.root / "session"
        self.store.mkdir(mode=0o700)
        self.peer = Tests(self.store, str(EXE), Codec())
        self.model = self.root / "secret model.gguf"
        self.saved = self.store / (A + ".sdp")
        write(self.model, "granite")

    def cli(self, *args, code=4, pin="new", exe=EXE):
        result = subprocess.run(
            [sys.executable, "-B", ROOT / "run_turn.py", exe, self.store, A, pin, *args],
            check=False,
            capture_output=True,
            input=b"private question",
            timeout=20,
        )
        self.assertEqual(result.returncode, code, result.stderr + result.stdout)
        if code == 2:
            self.assertFalse(result.stdout)
            return
        obj = json.loads(result.stdout)
        if code == 4:
            self.assertNotIn(b"secret model", result.stdout + result.stderr)
            self.assertNotIn(b"private question", result.stdout + result.stderr)
            self.assertNotIn(A.encode(), result.stdout + result.stderr)
            self.assertEqual(obj["contract"], "nanshe.startup/1")
            self.assertEqual(obj["phase"], "startup")
            self.assertEqual(obj["receipt"], "none")
            self.assertNotIn("ticket", obj)
            self.assertNotIn("next_pin", obj)
        return obj

    def refusal(self, reason, *settings, profile="granite"):
        obj = self.cli("--" + profile, self.model, *settings)
        self.assertEqual(obj["reason"], reason, obj)
        self.assertTrue(obj["retired"] and not obj["quarantined"])
        self.assertEqual(obj["profile"], profile)
        self.assertEqual(STARTUP_CODES[obj["process_exit"]], reason)
        self.assertFalse(self.saved.exists())
        return obj

    def test_discovery_backend_and_strict_limits(self):
        schema = json.loads((ROOT / "service-v1.json").read_text())
        self.assertNotIn("startup", CAPS)
        startup = json.loads(subprocess.check_output([EXE, "--describe-startup"], timeout=10))
        self.assertEqual(startup["service"], CAPS["contract"])
        self.assertEqual(startup["contract"], "nanshe.startup/1")
        self.assertEqual(startup["contract"], schema["startup"])
        self.assertEqual(startup["exits"], schema["startup_exits"])
        self.assertEqual(schema["startup_exits"], {str(k): v for k, v in STARTUP_CODES.items()})
        self.assertEqual(LOADER is not None, "granite" in CAPS["profiles"])
        for option in (
            "--load-ms=0",
            "--load-ms=120001",
            "--ram-mib=0",
            "--ram-mib=00",
            "--ram-mib=4294967296",
        ):
            self.cli("--granite", self.model, option, code=2)
        self.cli("--fixture", "--load-ms=1000", code=2)
        if not LOADER:
            self.refusal("backend_unavailable")
        elif not CAPS["cuda_build"]:
            self.assertEqual(
                self.refusal("cuda_unavailable", "--gpu-layers=1")["backend_requested"], "cuda"
            )

    def test_failed_spawn_closes_descriptors(self):
        before = len(os.listdir("/proc/self/fd"))
        self.peer.exe = str(self.root / "absent")
        for _ in range(16):
            with self.assertRaisesRegex(StartupFailure, "launch_failed"):
                Client(self.peer, model=self.model, supervised=True)
        self.assertEqual(len(os.listdir("/proc/self/fd")), before)
        report = self.cli("--granite", self.model, exe=self.peer.exe)
        self.assertFalse(report["retired"] or report["quarantined"])
        self.assertEqual(report["reason"], "launch_failed")

    def test_stuck_process_quarantine_busy_and_recovery(self):
        # Deliberately ignores EOF. It can always exit by itself even on test failure.
        stub = self.root / "delayed worker"
        stub.write_text("#!/bin/sh\nexec sleep 2.3\n")
        stub.chmod(0o700)
        fake = Tests(self.store, str(stub), Codec())
        child = Client(fake, model=self.model, supervised=True, settings=["--load-ms=50"])
        try:
            with self.assertRaisesRegex(StartupFailure, "model_busy"):
                Client(self.peer, model=self.model, supervised=True)
            start = time.monotonic()
            with self.assertRaisesRegex(StartupFailure, "controller_deadline") as cm:
                child.start()
            self.assertTrue(cm.exception.pending)
            self.assertIsNone(cm.exception.process_exit)
            self.assertLess(time.monotonic() - start, 2)
            with self.assertRaisesRegex(StartupFailure, "model_busy"):
                Client(self.peer, model=self.model, supervised=True)
        finally:
            self.assertEqual(child.proc.wait(timeout=5), 0)
            child.close()
        self.assertFalse(self.saved.exists())
        retry = Client(self.peer, model=self.model, supervised=True)
        self.assertIsNotNone(retry.close())

    def test_cancel_before_launch_and_while_waiting(self):
        with self.assertRaisesRegex(StartupFailure, "stop_requested"):
            Client(self.peer, model=self.model, supervised=True, stop=lambda: True)
        stub = self.root / "cooperative"
        stub.write_text("#!/bin/sh\nread data || exit 54\nexit 99\n")
        stub.chmod(0o700)
        stop = False
        c = Client(
            Tests(self.store, str(stub), Codec()), model=self.model, supervised=True, stop=lambda: stop
        )
        stop = True
        with self.assertRaisesRegex(StartupFailure, "load_cancelled") as cm:
            c.start()
        self.assertEqual(cm.exception.process_exit, 54)
        self.assertFalse(cm.exception.pending or self.saved.exists())

    @unittest.skipUnless(LOADER, "requires CPU loader")
    def test_real_preload_disconnect(self):
        # Release the real executable at EOF with the original inherited socket and PID.
        # No authorized user content has crossed the link.
        gate = self.root / "launch gate"
        gate.write_text(
            "#!/usr/bin/env python3\nimport os,sys\nassert os.read(0,1)==b''\n"
            f"exe={str(EXE)!r}\nos.execv(exe,[exe,*sys.argv[1:]])\n"
        )
        gate.chmod(0o700)
        self.peer.exe = str(gate)
        c = Client(self.peer, model=self.model, supervised=True)
        c.s.close()
        self.assertEqual(c.proc.wait(timeout=5), 54)
        self.assertFalse(self.saved.exists())

    @unittest.skipUnless(LOADER, "requires CPU loader")
    def test_real_veto_and_recovery(self):
        result = subprocess.run([LOADER, self.model], check=False, capture_output=True, timeout=30)
        self.assertEqual(result.returncode, 0, result.stderr[-1500:])
        self.assertEqual(result.stdout.count(b"PASS actual loader veto"), 6)
        print(result.stdout.decode(), end="")

    @unittest.skipUnless(LOADER, "requires CPU loader")
    def test_special_files_and_links(self):
        self.model.unlink()
        self.refusal("file_missing")
        self.model.symlink_to(EXE)
        self.refusal("file_type")
        self.model.unlink()
        os.mkfifo(self.model)
        self.refusal("file_type")
        self.model.unlink()
        self.model.mkdir()
        self.refusal("file_type")

    @unittest.skipUnless(LOADER, "requires CPU loader")
    def test_gguf_bounds_and_tensor_validation(self):
        original = self.model.read_bytes()

        def u64(n):
            return struct.pack("<Q", n)

        def pair(k, t, v):
            return string(k) + struct.pack("<I", t) + v

        valid = original[:16]
        dup = pair("name", 4, b"\0" * 4)
        for reason, data in (
            ("gguf_header", original[:16]),
            ("gguf_header", b"bad!" + original[4:]),
            ("gguf_header", b"GGUF" + struct.pack("<I", 4) + original[8:]),
            ("gguf_metadata", valid + u64(4097)),
            ("gguf_metadata", valid + u64(1) + u64(2**64 - 1)),
            ("gguf_metadata", valid + u64(2) + dup * 2),
            ("gguf_metadata", valid + u64(1) + pair("items", 9, struct.pack("<IQ", 9, 1))),
            ("gguf_metadata", valid + u64(1) + pair("items", 9, struct.pack("<IQ", 8, 2000001))),
            (
                "gguf_metadata",
                original.replace(
                    string("granite.embedding_length") + struct.pack("<II", 4, 32),
                    string("granite.embedding_length") + struct.pack("<II", 4, 0),
                ),
            ),
            (
                "gguf_metadata",
                valid
                + u64(struct.unpack_from("<Q", original, 16)[0] + 1)
                + pair("split.count", 2, b"\2\0")
                + original[24:],
            ),
            ("model_load", original[:-8192]),
        ):
            with self.subTest(reason=reason, size=len(data)):
                self.model.write_bytes(data)
                self.refusal(reason)

    @unittest.skipUnless(LOADER, "requires CPU loader")
    def test_admission_limits_profiles_and_context(self):
        self.refusal("profile_mismatch", profile="qwen4")
        self.refusal("ram_reservation", "--ram-mib=64")
        with self.model.open("ab") as f:
            f.truncate(1048577)
        self.refusal("weight_budget", "--model-mib=1")
        self.model.unlink()
        write(self.model, "granite", 63)
        self.refusal("context_size")
        self.model.unlink()
        write(self.model, "qwen2")
        self.refusal("profile_mismatch")
        obj = self.cli(
            "--qwen4",
            self.model,
            "--model-mib=1",
            "--ram-mib=65",
            "--load-ms=15000",
            "--threads=1",
            "--gpu-layers=0",
            "--tokens=8",
            code=0,
        )
        self.assertEqual(obj["answer"], "Z")

    @unittest.skipUnless(LOADER, "requires CPU loader")
    def test_repeated_start_disconnect_and_commit(self):
        count = len(os.listdir("/proc/self/fd"))
        for _ in range(6):
            c = Client(self.peer, model=self.model, supervised=True)
            c.start()
            self.assertEqual(c.close(), 2)
            self.assertFalse(self.saved.exists())
        self.assertEqual(len(os.listdir("/proc/self/fd")), count)
        args = ["--granite", self.model, "--threads=1"]
        pin = self.cli(*args, code=0)["next_pin"]
        before = self.saved.read_bytes()
        self.assertEqual(self.cli(*args, "--ram-mib=1", pin=pin)["reason"], "ram_reservation")
        self.assertEqual(self.saved.read_bytes(), before)
        self.assertEqual(self.cli(*args, code=0, pin=pin)["receipt"], "committed")


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]], verbosity=2)
