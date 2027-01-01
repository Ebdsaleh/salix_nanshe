"""Linux client conformance for the experimental Nanshe service. No external requests."""

import json
import struct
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
    Tests,
    digest,
    frame,
    packet,
    read_saved,
    snapshot_rows,
    verify_snapshot,
)

HERE = Path(__file__).resolve().parent
ENDPOINT = Path(sys.argv[1]).resolve()
NET = "--net" in sys.argv
MODEL = "--llama" in sys.argv
SCHEMA = json.loads((HERE / "service-v1.json").read_text())


class Service(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="Service v1 ")
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.peer = Tests(self.root, str(ENDPOINT), Codec())

    def cli(self, *args, user="hello", root=None, pin="new", code=0):
        proc = subprocess.run(
            [sys.executable, "-B", HERE / "run_turn.py", ENDPOINT, root or self.root, A, pin, *args],
            check=False,
            input=user.encode(),
            capture_output=True,
            timeout=25,
        )
        self.assertEqual(proc.returncode, code, proc.stderr + proc.stdout)
        if code not in (0, 3):
            self.assertFalse(proc.stdout)
            return None
        obj = json.loads(proc.stdout)
        self.assertEqual(obj["contract"], SCHEMA["contract"])
        self.assertIn(obj["outcome"], SCHEMA["outcomes"])
        self.assertEqual(obj["receipt"], "committed" if not code else "retired")
        if code:
            self.assertEqual(obj["next_pin"], pin)
        return obj

    def test_discovery_and_golden(self):
        desc = json.loads(subprocess.check_output([ENDPOINT, "--describe-service"], timeout=5))
        for key in (
            "contract",
            "experimental",
            "online_default",
            "mask",
            "max_prompt",
            "max_body",
            "context_bytes",
            "max_pairs",
        ):
            self.assertEqual(desc[key], SCHEMA[key])
        self.assertEqual(desc["profiles"], ["fixture", "granite", "qwen4"] if MODEL else ["fixture"])
        self.assertEqual(desc["research"], NET)
        self.assertIsInstance(desc["cuda_build"], bool)
        golden = json.loads((HERE / "golden.json").read_text())
        cid = int.from_bytes(bytes.fromhex(golden["correlation_le_hex"]), "little")
        for label, raw in golden["frames"].items():
            name = label.removeprefix("cancelled_")
            data = bytes.fromhex(raw)
            frame = SCHEMA["framing"]
            magic, version, kind, length, _, _ = struct.unpack_from(frame["format"], data)
            self.assertEqual(
                (magic, version, kind, length), (b"NSH2", 2, frame["types"][name], len(data) - 24)
            )
            body = data[24:]
            fmt = SCHEMA["payloads"][name]
            if fmt.startswith("SDP1/"):
                self.assertEqual(body, packet(cid, body[74:]))
            else:
                self.assertEqual(len(body), struct.calcsize(fmt))
        self.assertEqual(list(self.root.iterdir()), [])

    def test_capacity(self):
        caps = json.loads(subprocess.check_output([ENDPOINT, "--describe-capacity"], timeout=5))
        self.assertEqual(caps, dict(contract="nanshe.capacity/1", prompt_bytes=4082,
                                    body_bytes=65536, snapshot_bytes=73728, max_pairs=4, mask=48))
        user = "a"*4078 + "🌿"
        self.assertEqual(self.cli("--fixture", user=user)["answer"], "Fixture: " + user)

    def test_controls_are_local(self):
        for arg in (
            "--tokens=0",
            "--tokens=2049",
            "--threads=1",
            "--tokens=02",
            "--model-mib=3",
            "--gpu-layers=0",
            "--tokens=+1",
            "--online",
        ):
            Client(self.peer, settings=[arg]).finish()
        Client(self.peer, settings=["--tokens=1", "--tokens=2"]).finish()
        Client(self.peer, route="page", network="online").finish()
        self.cli("--fixture", "--page", code=2)
        self.cli("--fixture", user="x" * 4083, code=1)
        self.assertEqual(list(self.root.iterdir()), [])

    def test_client_restart_in_an_empty_store(self):
        first = self.cli("--fixture")
        self.assertEqual(first["answer"], "Fixture: hello")
        before = first["next_pin"]
        old = self.root / (A + ".sdp")
        self.assertEqual(digest(read_saved(old)).hex(), before)
        fresh = self.root / "fresh"
        fresh.mkdir(mode=0o700)
        self.cli("--fixture", "--context-file", old, pin="0" * 64, root=fresh, code=1)
        self.assertEqual(list(fresh.iterdir()), [])
        follow = self.cli("--fixture", "--context-file", old, pin=before, user="recall", root=fresh)
        self.assertNotEqual(first["correlation"], follow["correlation"])
        self.assertIn("Prior assistant: Fixture: hello", follow["answer"])
        self.assertEqual(len(snapshot_rows(read_saved(fresh / old.name), A, True)), 2)
        self.assertEqual(digest(read_saved(old)).hex(), before)
        self.assertEqual(self.cli("--fixture", "--tokens", "1", pin=before, code=3)["stop"], 4)
        self.assertEqual(digest(read_saved(old)).hex(), before)

    def test_reject_rehashed_receipt_substitution(self):
        self.peer.exchange("first")
        c = self.peer.exchange("second")
        saved = read_saved(c.path)
        prev, current = snapshot_rows(saved, A, True)

        def encode(*rows):
            raw = saved[88:125] + bytes([len(rows)])
            for cid, ack, final, user, answer in rows:
                raw += struct.pack("<QB", cid, ack) + final
                for field in (user, answer):
                    b = packet(cid, field)
                    raw += struct.pack("<I", len(b)) + b
            return packet(rows[-1][0], raw, b"application/octet-stream", 2)

        self.assertEqual(encode(prev, current), saved)
        for key, fixture in ((B, True), (A, False)):
            with self.assertRaises(ValueError):
                snapshot_rows(saved, key, fixture)
        cid, ack, f, user, body = current
        for changed in (
            encode(current),
            encode(current, current),
            encode(prev, prev),
            encode(prev, (cid, ack + 1, f, user, body)),
            encode(prev, (cid, ack, f, b"other", body)),
            encode(prev, (cid, ack, f[:40] + struct.pack("<Q", 99) + f[48:], user, body)),
            encode(prev, (cid, ack, f[:48] + digest(b"X" * len(body)), user, b"X" * len(body))),
            encode(prev, (cid, ack, b"\x02" + f[1:], user, body)),
            encode(prev, (cid, ack, f, b"/online", body)),
            encode(prev, (cid, ack, f, b"<|system", body)),
            encode((prev[0], 1, prev[2], b"changed", prev[4]), current),
        ):
            with self.assertRaises(ValueError):
                verify_snapshot(changed, A, True, [prev], current)
        self.assertEqual(verify_snapshot(saved, A, True, [prev], current), self.peer.pins[A])

    def test_cap_and_stop(self):
        c = Client(self.peer)
        c.start(prompt_cap=4)
        c.prompt("slow")
        c.cancel()
        self.assertEqual(c.result(), 5)
        self.assertIn(c.acks, ([1], [3]))
        c.ack()
        self.assertFalse(c.path.exists())
        c = Client(self.peer)
        c.start(prompt_cap=4)
        c.send(frame(3, 2, 0, packet(c.cid, b"12345")))
        self.assertIsNone(c.record())
        c.finish()
        self.assertFalse(c.path.exists())

    def test_research_is_explicit(self):
        refused = self.peer.exchange("willow", 3, route="page")
        self.assertFalse(refused.source or refused.path.exists())
        if NET:
            self.peer.exchange("q" * 201, 3, route="search-open-first", network="scripted")
            obj = self.cli("--fixture", "--scripted", "--search-open-first", user="willow")
            self.assertEqual(obj["answer"], "White willow is Salix alba [1].")
            self.assertTrue(obj["source"].startswith("[1] "))
        else:
            Client(self.peer, route="page", network="scripted").finish()

    def test_model_admission(self):
        model = self.root / "synthetic weights.gguf"
        write(model, "granite")
        for args in (["--threads=5"], ["--gpu-layers=129"], ["--model-mib=0"]):
            Client(self.peer, model=model, settings=args).finish()
        if not MODEL:
            Client(self.peer, model=model).finish()
            return
        Client(self.peer, model=model, profile="qwen4").finish()
        desc = json.loads(subprocess.check_output([ENDPOINT, "--describe-service"], timeout=5))
        if not desc["cuda_build"]:
            Client(self.peer, model=model, settings=["--gpu-layers=1"]).finish()
        with model.open("ab") as out:
            out.truncate(2 << 20)
        Client(self.peer, model=model, settings=["--model-mib=1"]).finish()
        self.assertFalse((self.root / (A + ".sdp")).exists())

    def test_cpu_backend(self):
        if not MODEL:
            return
        for arch, profile in (("granite", "granite"), ("qwen2", "qwen4")):
            model = self.root / (arch + ".gguf")
            write(model, arch)
            root = self.root / arch
            root.mkdir(mode=0o700)
            args = ["--" + profile, model, "--threads", "2", "--model-mib", "1"]
            obj = self.cli(*args, root=root)
            self.assertEqual((obj["answer"], obj["backend"], obj["tokens"]["sampled"]), ("Z", 1, 2))
            part = self.cli(*args, "--tokens", "1", root=root, pin=obj["next_pin"], code=3)
            self.assertEqual((part["outcome"], part["stop"]), ("partial", 4))
            print("PASS llama.cpp CPU synthetic", arch, "profile", profile, "EOG and limited decode")

    def test_short_context(self):
        if not MODEL:
            return
        model = self.root / "short.gguf"
        write(model, "granite", 512)
        args = ["--granite", model, "--tokens", "50"]
        pin = "new"
        for _ in range(2):
            pin = self.cli(*args, user="x" * 180, pin=pin)["next_pin"]
        path = self.root / (A + ".sdp")
        self.assertEqual(len(snapshot_rows(read_saved(path), A, False)), 2)
        obj = self.cli(*args, pin=pin, user="y" * 710, code=3)
        self.assertEqual(
            (obj["outcome"], obj["stop"], obj["diagnostic"], obj["tokens"]["sampled"]),
            ("refused", 13, 2, 0),
        )
        self.assertEqual(digest(read_saved(path)).hex(), pin)


if __name__ == "__main__":
    if not MODEL:
        del Service.test_cpu_backend, Service.test_short_context
    unittest.main(argv=sys.argv[:1], verbosity=2)
