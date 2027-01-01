"""Drive the B07 --witness CLI with isolated Desktop and failure injection. Developer evidence only."""

import contextlib
import hashlib
import io
import json
import runpy
import shutil
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest.mock import patch

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parents[1] / "integration/nsh2_sdp1"))
import pull_tests as p
import qualify_b03 as q
from gate_diagnostics import Gate


class Witness(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        p.isolated()
        temp = tempfile.TemporaryDirectory(prefix="B07 witness ")
        cls.addClassCleanup(temp.cleanup)
        cls.dest = Path(temp.name)
        cls.pin = p.git(p.ROOT, "rev-parse", "HEAD").decode().strip()

    def case(self, scenario, rc, stage):
        old = {f: f.read_bytes() for f in self.dest.iterdir()}
        pin = "0" * 40 if scenario == "pin" else self.pin
        which = shutil.which
        run = Gate.run

        def tools(name, *a, **kw):
            if name == "cmd.exe":
                return "cmd.exe" if scenario != "missing" else None
            return which(name, *a, **kw)

        def child(g, label, *args, **kwargs):
            if scenario == "timeout":
                return run(g, label, sys.executable, "-c", "import time; time.sleep(15)", timeout=0.3)
            if scenario == "exit":
                return run(
                    g, label, sys.executable, "-c", "import sys; print('fixture failed'); sys.exit(17)"
                )
            return run(g, label, *args, **kwargs)

        path = HERE / "pull_tests.py"
        output = io.StringIO()
        with contextlib.ExitStack() as stack:
            for item in (
                patch.object(q, "desktop", return_value=self.dest),
                patch.object(shutil, "which", tools),
                patch.object(Gate, "run", child),
                patch.object(sys, "argv", [str(path), "--witness", pin]),
                contextlib.redirect_stdout(output),
            ):
                stack.enter_context(item)
            with self.assertRaises(SystemExit) as exc:
                runpy.run_path(str(path), run_name="__main__")
        text = output.getvalue()
        self.assertEqual(exc.exception.code, rc, text)
        for f, b in old.items():
            self.assertEqual(f.read_bytes(), b)
        (archive,) = [f for f in self.dest.glob("*.zip") if f not in old]
        side = Path(str(archive) + ".sha256")
        self.assertIn(str(archive), text)
        self.assertIn(str(side), text)
        self.assertEqual(
            side.read_text(),
            hashlib.sha256(archive.read_bytes()).hexdigest() + "  " + archive.name + "\n",
        )
        with zipfile.ZipFile(archive) as z:
            self.assertIsNone(z.testzip())
            info = json.loads(z.read("manifest.json"))
            self.assertEqual(info["result"], ["PASS", "RED", "BLOCKED"][rc])
            self.assertEqual(info["native_endpoint"], "NOT_RUN")
            self.assertIn(stage, z.read("gate.txt").decode())
            self.assertIn(stage, text)
            for name, d in json.loads(z.comment)["files"].items():
                self.assertEqual(hashlib.sha256(z.read(name)).hexdigest(), d["sha256"])

    def test_pin(self):
        self.case("pin", 2, "stage=source")

    def test_prerequisite(self):
        self.case("missing", 2, "stage=prerequisites")

    def test_child_exit(self):
        self.case("exit", 1, "exit=17")

    def test_timeout(self):
        self.case("timeout", 1, "exit=timeout")

    def test_success(self):
        self.case("ok", 0, "Ran 7 tests in")


if __name__ == "__main__":
    unittest.main(verbosity=2)
