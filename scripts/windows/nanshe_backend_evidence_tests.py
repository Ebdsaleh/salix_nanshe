"""Portable fixtures only. No native, model quality or physical CUDA claims."""
import hashlib
import json
import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent))
import nanshe_backend_evidence as b
from nanshe_native import Native, Refusal


def registry(path):
    names = sorted(b.REQUIRED | {"nanshe.adaptive.case%d" % i for i in range(58)}
                   | {"nanshe.gpu_policy.case%d" % i for i in range(17)})
    rows = []
    for name in names:
        row = dict(name=name, command=["test"])
        if name in b.PIPE:
            row["command"] = [str(path / b.SERVER), b.PIPE[name]]
        if name in b.DEFERRED:
            row["command"].append("expect=deferred")
            row["properties"] = [dict(name="SKIP_RETURN_CODE", value=77)]
        rows.append(row)
    return dict(kind="ctestInfo", version=dict(major=1), tests=rows)


def junit(names):
    rows = []
    for n in names:
        result = '<skipped message="SKIP_RETURN_CODE=77"/><system-out>DEFERRED</system-out>' if n in b.DEFERRED else ""
        rows.append(f'<testcase name="{n}" status="run">{result}</testcase>')
    return f'<testsuite tests="{len(names)}" skipped="2">' + "".join(rows) + "</testsuite>"


def fixture(folder, head, cuda=True, layers=12, profile="granite"):
    status = "gpu_requested_loaded" if layers else "cpu_loaded"
    (folder / "cuda_server_stdout.txt").write_text(
        f"Profile={profile} cpu_fallback=strict cuda_compiled={'yes' if cuda else 'no'} "
        f"gpu_runtime_available=yes configured_gpu_layers={layers} requested_gpu_layers={layers} "
        f"cpu_fallback_used=no status={status}\n")
    log = f"offloaded {layers}/25 layers to GPU\n" if cuda else ""
    for i, label in enumerate(("talk", "repo"), 1):
        answer = f"Hi {i} 🙂\nbye".encode()
        (folder / f"cuda_client_{label}_stdout.txt").write_bytes(answer.replace(b"\n", b"\r\n")+b"\r\n")
        sha = hashlib.sha256(answer).hexdigest()
        log += (f"[Nanshe] feature_execution v=1 source_commit={head} seq={i} ticket={i} "
                "budget=adaptive composition=frame result_kind=typed outcome=completed marked=0 stop=eog "
                "pid=11 process_start_100ns=21 worker_instance=1 sampled=measured:4 accepted=measured:3 "
                "emitted=measured:3 backend=unknown candidate_total_tokens=128 applied_total_tokens=unknown "
                f"body_bytes={len(answer)} payload_bytes={len(answer)} body_sha256={sha} "
                f"payload_sha256={sha} transport_receipt=unknown\n")
    (folder / "cuda_server_stderr.txt").write_text(log)


class Controls(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="Backend simulation ")
        self.addCleanup(tmp.cleanup)
        self.path = Path(tmp.name)
        self.head = "a" * 40

    def test_modes(self):
        for cuda, layers in [(False, 0), (True, 0), (True, 12)]:
            fixture(self.path, self.head, cuda, layers)
            row = b.witness(self.path, self.head, cuda, layers, "granite")
            self.assertEqual(row["VCCC"], "UNCORRELATED")
            self.assertEqual(row["turns"][0]["transport_receipt"], "unknown")

    def test_placement_and_producer_fail_closed(self):
        for old, new in [("12/25", "0/25"), ("12/25", "26/25"), ("offloaded", "requested"),
                         ("12/25", "1/1 layers to GPU offloaded 12/25"),
                         ("payload_sha256=", "payload_sha256=x"), ("body_sha256=", "body_sha256=x"),
                         ("ticket=1", "ticket=2"), ("pid=11", "pid=24"), ("seq=1", "seq=2"),
                         ("completed", "partial"), ("stop=eog", "stop=unknown"),
                         ("marked=0", "marked=1"), ("measured:4", "unknown"),
                         (self.head, "b"*40), ("feature_execution", "other")]:
            with self.subTest(old=old, new=new):
                fixture(self.path, self.head)
                p = self.path / "cuda_server_stderr.txt"
                p.write_text(p.read_text().replace(old, new, 1))
                with self.assertRaises(Refusal):
                    b.witness(self.path, self.head, True, 12, "granite")

    def test_bad_device_or_fallback(self):
        for old, new in [("used=no", "used=yes"), ("compiled=yes", "compiled=no"),
                         ("configured_gpu_layers=12", "configured_gpu_layers=120"),
                         ("available=yes", "available=no")]:
            fixture(self.path, self.head)
            p = self.path / "cuda_server_stdout.txt"
            p.write_text(p.read_text().replace(old, new))
            with self.assertRaises(Refusal):
                b.witness(self.path, self.head, True, 12, "granite")

    def test_client_corruption(self):
        fixture(self.path, self.head)
        for bad in [b"", b"different\n", b"\xff\n"]:
            (self.path / "cuda_client_talk_stdout.txt").write_bytes(bad)
            with self.assertRaises((Refusal, UnicodeError)):
                b.witness(self.path, self.head, True, 12, "granite")

    def test_registry(self):
        data = registry(self.path)
        names = b.discover(json.dumps(data), self.path)
        xml = junit(names)
        b.reconcile(xml, names)
        for bad in [xml.replace("DEFERRED", "PASS", 1), xml.replace('status="run"', 'status="notrun"'),
                    xml.replace("testcase", "wrong"), xml.replace("skipped=", 'failures="1" skipped=')]:
            with self.assertRaises(Refusal):
                b.reconcile(bad, names)
        for mutation in ("missing", "disabled", "duplicate", "wrong", "empty"):
            data = registry(self.path)
            rows = data["tests"]
            pipe = next(row for row in rows if row["name"] in b.PIPE)
            if mutation == "missing":
                rows.remove(pipe)
            elif mutation == "disabled":
                pipe["properties"] = [dict(name="DISABLED", value=True)]
            elif mutation == "duplicate":
                rows.append(pipe)
            elif mutation == "wrong":
                pipe["command"][-1] = "--wrong"
            else:
                pipe["command"] = []
            with self.assertRaises(Refusal):
                b.discover(json.dumps(data), self.path)

    def test_invalid_settings(self):
        with patch.object(b.profiles, "resolve", side_effect=lambda p, *_: (self.path/p, "fixture")):
            for layers in ("0", "129", "-1", "bad", "12"):
                with self.assertRaises(b.Blocked):
                    b.inputs(dict(LOCALAPPDATA=str(self.path), NANSHE_GPU_LAYERS=layers,
                                  NANSHE_CUDA_ROOT=str(self.path)), True)

    def simulate(self, fail):
        r = Native()
        r.head = self.head
        toolkit = self.path / "toolkit"
        (toolkit/"bin").mkdir(parents=True)
        for file in ("nvcc.exe", "cudart64_12.dll"):
            (toolkit/"bin"/file).touch()
        models = {p: self.path/p for p in b.profiles.PROFILES}
        for model in models.values():
            model.write_text(model.name)
        seen = []

        def run(stage, *args, **kwargs):
            seen.append(stage)
            self.assertNotIn("NANSHE_BUDGET", os.environ)
            self.assertFalse({"pull", "install", "fetch"}.intersection(map(str, args)))
            r.gate.exit = 0
            if stage == fail:
                if stage.endswith("-source-search"):
                    r.gate.exit = 7
                    raise Refusal("scan cap")
                if stage.startswith("C"):
                    r.gate.exit = 5
                    (args[-1]/"cuda_client_repo_stderr.txt").write_bytes(
                        b"RED: server failed or rejected inference")
                    raise Refusal("child failed")
                raise Refusal("simulated build failure")
            if stage.endswith("-configure"):
                path = Path(args[args.index("-B")+1])
                flags = [x[2:] for x in args if str(x).startswith("-D")]
                (path/"CMakeCache.txt").write_text("\n".join(
                    f.replace("=", ":BOOL=", 1) if ":" not in f.split("=")[0] else f for f in flags))
                if stage.startswith("cuda"):
                    self.assertIn("CMAKE_CUDA_ARCHITECTURES=75", flags)
            elif stage.endswith("-build"):
                for exe in (b.SERVER, b.CLIENT, b.SEARCH):
                    (args[2]/exe).write_bytes(b"MZ" + bytes(58) + (64).to_bytes(4, "little") + b"PE\0\0\x64\x86")
            elif stage.endswith(("-depth6", "-depth7")):
                nested = args[1] / "src/datapacket/windows/research/tests/fixtures"
                self.assertTrue(nested.is_dir())
                self.assertEqual((nested / "deeper").exists(), stage.endswith("-depth7"))
                self.assertTrue((args[1] / "src/core/InferenceWorker.cpp").is_file())
                if stage.endswith("-depth7"):
                    self.assertTrue(kwargs["probe"])
                    r.gate.exit = 0 if fail == "overflow-accepted" else 7
                    return None
                return b.SOURCE
            elif stage.endswith("-source-search"):
                self.assertEqual(args[1:], (b.ROOT, b.SYMBOL))
                self.assertTrue(kwargs["quiet"])
                return b.SOURCE + b" (bytes=100)\r\nLINE 23: InferenceWorker::InferenceWorker(\r\n"
            elif stage.endswith("-registry"):
                return json.dumps(registry(args[2])).encode()
            elif stage.endswith("-ctest"):
                args[-1].write_text(junit(b.discover(json.dumps(registry(args[2])), args[2])))
            else:
                self.assertEqual(os.environ["NANSHE_FEATURE_EXECUTION"], "1")
                fixture(args[-1], self.head, not stage.startswith("C0"), int(args[-2]), args[-5])

        r.gate.run = run
        with patch.object(b, "campaign"), patch.object(b, "inputs", side_effect=[
                (models, None, 0), (models, toolkit, 12)]), patch.object(
                b.profiles, "compiler_version", return_value=(12, 0)), patch.dict(os.environ, NANSHE_BUDGET="legacy"):
            b.run_backend_profile(r, self.path)
            self.assertEqual(os.environ["NANSHE_BUDGET"], "legacy")
        return r, seen

    def test_sequential_campaign(self):
        r, seen = self.simulate(None)
        self.assertEqual(r.result(), "PASS", r.gate.failures)
        self.assertEqual([s for s in seen if s.startswith("C")],
                         [f"C{i}-{p}" for i in range(3) for p in b.profiles.PROFILES])

    def test_overflow_cannot_pass(self):
        r, _ = self.simulate("overflow-accepted")
        self.assertEqual(r.result(), "RED")
        self.assertEqual(r.meta["backend"]["cuda-model-source-search"]["status"], "RED")

    def test_scan_cap_remains_red_without_skipping_smoke(self):
        r, seen = self.simulate("cpu-model-source-search")
        self.assertEqual(r.result(), "RED")
        self.assertEqual(r.meta["backend"]["cpu-model-source-search"]["exit"], 7)
        self.assertEqual(len([s for s in seen if s.startswith("C")]), 6)

    def test_original_exit_five_retained(self):
        r, seen = self.simulate("C0-granite")
        obs = r.meta["backend"]["C0-granite-observations"]
        self.assertEqual(obs["smoke_exit"], 5)
        self.assertEqual(obs["repo"]["client"], "nonresponse_empty_or_error")
        self.assertEqual(r.rows["C0-granite"], "RED")
        self.assertIn("C2-qwen4", seen)
        self.assertEqual(r.result(), "RED")

    def test_red_observations_are_bounded_and_body_free(self):
        fixture(self.path, self.head)
        log = self.path / "cuda_server_stderr.txt"
        log.write_bytes(log.read_bytes().replace(b"stop=eog", b"stop=deadline", 1)
                        .replace(b"stop=eog", b"stop=PRIVATE"))
        err = self.path / "cuda_client_repo_stderr.txt"
        err.write_bytes(b"RED: model NSH1 timed out or frame failed\r\n")
        out = self.path / "cuda_client_talk_stdout.txt"
        out.write_bytes(b"SYNTHETIC TEST ONLY: PRIVATE")
        obs = b.smoke_observations(self.path, 12)
        self.assertEqual(obs["talk"]["client"], "synthetic_or_error_marker")
        self.assertEqual(obs["talk"]["stop"], "deadline")
        self.assertEqual(obs["repo"]["stop"], "unknown")
        self.assertEqual(obs["repo"]["client"], "timeout_or_frame_failure")
        self.assertNotIn("PRIVATE", json.dumps(obs))
        self.assertEqual(obs["observed_layers"], (12, 25))
        out.write_bytes(b"")
        self.assertEqual(b.smoke_observations(self.path, 0)["talk"]["client"], "empty")
        out.write_bytes(b"x" * ((2 << 20) + 1))
        self.assertEqual(b.smoke_observations(self.path, 0)["talk"]["client"], "no_capture")

    def test_build_failure(self):
        r, seen = self.simulate("cuda-model-build")
        self.assertEqual(r.result(), "RED")
        self.assertNotIn("cuda-model-ctest", seen)
        self.assertEqual(r.rows["C2-granite"], "NOT_RUN")
        self.assertTrue(r.rows["C0-qwen4"].startswith("PASS"))


if __name__ == "__main__":
    unittest.main()
