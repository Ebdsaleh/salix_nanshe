"""Linux endpoint and real llama.cpp execution under bounded resource policies."""

import concurrent.futures
import json
import os
import socket
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

from tiny_model import write
from witness import (
    A,
    B,
    Client,
    Codec,
    StartupFailure,
    Tests,
    frame,
    read_saved,
    resource_report,
    snapshot_rows,
)

HERE = Path(__file__).resolve().parent
EXE = Path(sys.argv[1]).resolve()


class Resources(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="observed service ")
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.model = self.root / "private weight.gguf"
        self.long = self.root / "sustained.gguf"
        self.qwen = self.root / "q.gguf"
        write(self.model, "granite")
        write(self.long, "granite", repeat=True)
        write(self.qwen, "qwen2")
        self.peer = Tests(self.root, str(EXE), Codec())
        self.path = self.root / (A + ".sdp")

    def cli(
        self, *options, key=A, pin="new", model=None, profile="granite", code=0, user="hello", store=None
    ):
        cmd = [
            sys.executable,
            "-B",
            HERE / "run_turn.py",
            EXE,
            store or self.root,
            key,
            pin,
            "--" + profile,
            model or self.model,
            "--resources",
            "--threads=1",
            *options,
        ]
        result = subprocess.run(cmd, capture_output=True, input=user.encode(), timeout=25, check=False)
        self.assertEqual(result.returncode, code, (result.stderr, result.stdout))
        if code == 2:
            self.assertFalse(result.stdout)
            return
        obj = json.loads(result.stdout)
        if code == 4 and obj["process_exit"] == 2:
            self.assertIsNone(obj["resources"])
            return obj
        self.assertIsInstance(obj["resources"], dict)
        self.assertNotIn("private weight", str(obj["resources"]))
        if code == 4:
            self.assertTrue(obj["retired"] and not obj["quarantined"])
            self.assertEqual(obj["receipt"], "none")
            self.assertNotIn("next_pin", obj)
        else:
            self.assertEqual(obj["backend"], 1)
            self.assertEqual(obj["receipt"], "committed" if code == 0 else "retired")
        return obj

    def capture(self, tag, result):
        # No paths, prompts, replies, nonces or pins enter measurement evidence.
        print(
            "RESOURCE "
            + json.dumps(
                {
                    "case": tag,
                    "values": result["resources"],
                    "stop": result.get("stop"),
                    "outcome": result.get("outcome", result.get("reason")),
                },
                sort_keys=True,
            )
        )

    def test_operator_wait_and_isolated_discovery(self):
        policy = json.loads((HERE / "service-v1.json").read_text())
        self.assertEqual(policy["operator"]["pool-wait-ms"], [1, 5000])
        line = json.loads(subprocess.check_output([EXE, "--describe-contention"], timeout=5))
        self.assertEqual(set(line), {"contract", "capacity", "waiting", "expired_waiters"})
        self.assertEqual(line["contract"], "nanshe.contention/1")
        self.assertEqual(line["capacity"], policy["pool"]["wait_slots"])
        reply = self.cli("--pool-wait-ms=500", "--pool-mib=160")
        self.assertEqual(reply["receipt"], "committed")

    def test_discovery_and_invalid_controls(self):
        d = json.loads(subprocess.check_output([EXE, "--describe-resources"], timeout=10))
        schema = json.loads((HERE / "service-v1.json").read_text())["resources"]
        for key, value in schema.items():
            self.assertEqual(d[key], value)
        self.assertEqual(d["contract"], "nanshe.resources/1")
        self.assertTrue(d["cpu_build"] and d["rss_bytes"] > 0 and d["cpu_threads"] >= 1)
        if not d["cuda_device"]:
            self.assertIsNone(d["vram_free_bytes"])
            failure = self.cli("--gpu-layers=1", code=4)
            self.assertEqual(failure["reason"], "cuda_unavailable")
            self.assertEqual(failure["resources"]["placement"], "unavailable")
            self.capture("no_cuda", failure)
        for arg in [
            "--pool-wait-ms=0",
            "--pool-wait-ms=5001",
            "--pool-wait-ms=02",
            "--context=513",
            "--context=0",
            "--rss-mib=00",
            "--vram-mib=1",
            "--rss-mib=4294967296",
        ]:
            self.cli(arg, code=2)
        self.assertFalse(self.path.exists())

    def test_context_growth_and_accounting(self):
        granite = self.cli("--context=512")
        qwen = self.cli("--context=2048", model=self.qwen, profile="qwen4", key=B)
        for name, obj, ctx in (("granite_512", granite, 512), ("qwen4_2048", qwen, 2048)):
            self.capture(name, obj)
            v = obj["resources"]
            self.assertEqual(v["context_selected"], ctx)
            self.assertEqual(v["placement"], "cpu_buffers")
            self.assertEqual(v["threads_selected"], 1)
            self.assertIsNone(v["device_buffer_bytes"])
            self.assertEqual(v["kv_estimate_bytes"], 128 * ctx)
            self.assertEqual(v["context_buffer_bytes"], 128 * ctx)
            self.assertEqual(v["kv_used_estimate_bytes"], 128 * v["kv_positions_peak"])
            self.assertTrue(0 < v["kv_positions_peak"] <= ctx)
            self.assertTrue(v["compute_buffer_bytes"] and v["tensor_bytes"] and v["model_buffer_bytes"])
            self.assertGreaterEqual(v["rss_peak_bytes"], v["rss_loaded_bytes"])
            for k in (
                "rss_initial_bytes",
                "rss_loaded_bytes",
                "rss_after_release_bytes",
                "ram_available_min_bytes",
            ):
                self.assertGreater(v[k], 0)
        self.assertEqual(granite["resources"]["file_bytes"], self.model.stat().st_size)

    def test_measured_rejection_preserves_pin(self):
        pin = self.cli()["next_pin"]
        before = read_saved(self.path)
        failure = self.cli("--rss-mib=1", pin=pin, code=4)
        self.capture("rss_rejection", failure)
        self.assertEqual(failure["reason"], "memory_pressure")
        self.assertEqual(failure["resources"]["limit"], "rss_ceiling")
        self.assertGreater(failure["resources"]["rss_initial_bytes"], 1 << 20)
        self.assertEqual(before, read_saved(self.path))
        short = self.cli("--context=256", pin=pin, code=3)
        self.assertEqual((short["outcome"], short["stop"]), ("refused", 13))
        self.assertEqual(before, read_saved(self.path))
        self.assertNotEqual(pin, self.cli(pin=pin)["next_pin"])

    def test_sustained_tokens_and_degradation(self):
        normal = self.cli("--tokens=128", model=self.long, code=3)
        constrained = self.cli("--tokens=128", "--rss-mib=128", model=self.long, code=3)
        self.capture("normal_128", normal)
        self.capture("guarded_64", constrained)
        for obj, n in [(normal, 128), (constrained, 64)]:
            self.assertEqual((obj["outcome"], obj["stop"]), ("partial", 4))
            self.assertEqual(obj["tokens"]["accepted"], n)
            self.assertEqual(obj["answer"], "Z" * n)
            self.assertEqual(obj["resources"]["token_ceiling"], n)
        self.assertTrue(constrained["resources"]["warning"])
        self.assertEqual(constrained["resources"]["context_selected"], 1024)
        self.assertEqual(
            normal["resources"]["kv_positions_peak"] - constrained["resources"]["kv_positions_peak"], 64
        )
        smaller = self.cli("--tokens=7", "--rss-mib=128", model=self.long, code=3)
        self.assertEqual(smaller["tokens"]["accepted"], 7)
        self.assertFalse(self.path.exists())

    def test_restarts_stale_receipt_and_recovery(self):
        pins = []
        for i in range(8):
            result = self.cli("--context=512", pin=pins[-1] if pins else "new", user=f"turn {i}")
            pins.append(result["next_pin"])
            rows = snapshot_rows(read_saved(self.path), A, False)
            self.assertEqual(
                [r[-2].decode() for r in rows], [f"turn {j}" for j in range(max(0, i - 3), i + 1)]
            )
        self.assertEqual(len(set(pins)), 8)
        original = read_saved(self.path)
        late = Client(self.peer, model=self.model, expected=pins[-2], supervised=True, report=True)
        with self.assertRaises(StartupFailure):
            late.start()
        self.assertEqual(late.proc.returncode, 2)
        self.peer.pins[A] = pins[-1]
        c = Client(self.peer, model=self.model, supervised=True, report=True)
        c.start()
        c.prompt("untrusted duplicate")
        self.assertEqual(c.result(), 1)
        c.send(frame(6, 2, 1))
        c.send(frame(6, 2, 1))
        c.s.shutdown(socket.SHUT_WR)
        c.finish(2)
        self.assertEqual(read_saved(self.path), original)
        self.assertNotEqual(self.cli(pin=pins[-1])["next_pin"], pins[-1])

    def test_cancel_then_recover_same_store(self):
        # Actual prefill plus a model that keeps sampling until its budget.
        self.peer.exchange("first", 2, model=self.long, settings=["--tokens=1"], supervised=True)
        for _ in range(3):
            c = Client(
                self.peer,
                model=self.long,
                settings=["--threads=1", "--tokens=512"],
                supervised=True,
                report=True,
            )
            c.start()
            c.prompt("x" * 1000)
            c.cancel()
            self.assertEqual(c.result(), 5)
            self.assertEqual(c.final[1], 8)
            self.assertTrue(c.acks)
            c.ack()
            self.assertEqual(c.resources["placement"], "cpu_buffers")
            self.assertFalse(self.path.exists())
        c = self.peer.exchange("next", 2, model=self.long, settings=["--tokens=4"], supervised=True)
        self.assertEqual(c.body, b"ZZZZ")
        self.assertFalse(self.path.exists())

    def test_concurrent_admission_and_isolation(self):
        before = len(os.listdir("/proc/self/fd"))
        c = Client(self.peer, model=self.model, report=True, supervised=True)
        try:
            # Held past startup until this controller sends a prompt.
            c.start()

            def contender():
                with self.assertRaisesRegex(StartupFailure, "model_busy"):
                    Client(self.peer, key=B, model=self.model, supervised=True, report=True)

            with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
                jobs = [pool.submit(contender) for _ in range(12)]
                for job in jobs:
                    job.result()
            # A second controller has its own model slot. It must still
            # respect the endpoint's exclusive store lock before Hello.
            busy = self.cli(key=B, code=4)
            self.assertEqual((busy["process_exit"], busy["receipt"]), (2, "none"))
            self.assertFalse(self.path.exists())
            with tempfile.TemporaryDirectory() as independent:
                concurrent_turn = self.cli(key=B, store=Path(independent))
                self.assertEqual(concurrent_turn["outcome"], "completed")
                self.assertFalse((self.root / (B + ".sdp")).exists())
            c.prompt("first session")
            self.assertEqual(c.result(), 1)
            c.ack()
        finally:
            c.close()
        self.assertEqual(before, len(os.listdir("/proc/self/fd")))
        self.peer.exchange("other", model=self.model, key=B, supervised=True)
        self.assertEqual(len(snapshot_rows(read_saved(self.path), A, False)), 1)
        self.assertEqual(len(snapshot_rows(read_saved(self.root / (B + ".sdp")), B, False)), 1)

    def test_report_is_passive_bounded_and_optional(self):
        result = self.cli()
        sample = result["resources"]
        raw = json.dumps(sample).encode()
        self.assertEqual(resource_report(raw), sample)
        for value in (b"", raw + raw, raw + b" " * 2049, b'{"samples":0,' + raw[1:], b"null", b"\xff"):
            self.assertIsNone(resource_report(value))
        for key, value in [
            ("samples", -1),
            ("samples", True),
            ("threads_selected", 2**64),
            ("placement", "unknown"),
            ("extra", "text"),
            ("limit", []),
        ]:
            self.assertIsNone(resource_report(json.dumps({**sample, key: value}).encode()))


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]], verbosity=2)
