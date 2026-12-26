"""Disposable driver fixtures. No Windows acceptance credit or external fetch."""

import contextlib
import hashlib
import io
import subprocess
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET
import zipfile
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

import eridu
from gate_diagnostics import Gate, safe_tail


class Recovery(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="B02 fixtures ")
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.pin = self.root / "scripts/windows/nanshe_source_pin.py"
        self.pin.parent.mkdir(parents=True)
        self.pin.write_text("print('fixture pin')\n")
        self.args = SimpleNamespace(
            nanshe="a" * 40, vccc="b" * 40, vccc_root=self.root, fetch_vccc=False
        )

    def drive(self, paired, expected=1, platform="win32"):
        output = io.StringIO()
        # Exercise the real preflight, postflight, error handling and ZIP path.
        # Substitute only the platform descriptor, disposable pin script and test workload.
        host = SimpleNamespace(
            platform=platform, maxsize=2**63 - 1, executable=sys.executable
        )
        with contextlib.ExitStack() as stack:
            stack.enter_context(patch.object(eridu, "ROOT", self.root))
            stack.enter_context(patch.object(eridu, "sys", host))
            stack.enter_context(patch.object(eridu, "paired", paired))
            stack.enter_context(contextlib.redirect_stdout(output))
            self.assertEqual(expected, eridu.acceptance(self.args, self.root))
        (archive,) = self.root.glob("*.zip")
        sha = hashlib.sha256(archive.read_bytes()).hexdigest()
        self.assertEqual(
            (sha + "  " + archive.name + "\n").encode(),
            Path(str(archive) + ".sha256").read_bytes(),
        )
        with zipfile.ZipFile(archive) as z:
            self.assertIsNone(z.testzip())
            self.members = {name: z.read(name) for name in z.namelist()}
        self.log = self.members["gate.txt"].decode()
        self.console = output.getvalue()
        self.assertEqual(
            f"Nanshe {self.args.nanshe} VCCC {self.args.vccc}", self.log.splitlines()[0]
        )
        for value in (self.console, self.log):
            if expected:
                self.assertIn("RED stage=", value)
                self.assertNotIn(eridu.PASS, value)
            else:
                self.assertEqual(eridu.PASS, value.splitlines()[-1])
                self.assertNotIn("RED", value)
        self.assertLess(len(self.console), 3000)

    @staticmethod
    def failing_ctest(args, work, gate):
        child = work / "sample.py"
        child.write_text(
            "print('private-document-marker')\n"
            "print('VCCC chat receive outcome=3 committed=0')\n"
            "print('WinPair.cpp(67) rejected, last Win32 status 5')\n"
            "raise SystemExit(2)\n"
        )
        (work / "CTestTestfile.cmake").write_text(
            f'add_test(sdp1.windows.vccc "{Path(sys.executable).as_posix()}" "{child.as_posix()}")\n'
        )
        gate.run(
            "paired-tests",
            "ctest",
            "--test-dir",
            work,
            "--no-tests=error",
            "--output-on-failure",
            "-V",
            "--output-junit",
            work / "ctest.xml",
        )

    def test_real_ctest_exit_8_preserves_junit(self):
        self.drive(self.failing_ctest)
        for value in (
            "paired-tests exit=8",
            "ctest --test-dir <path>",
            "sdp1.windows.vccc Failed",
            "VCCC chat receive outcome=3 committed=0",
            "WinPair.cpp(67) rejected, last Win32 status 5",
        ):
            self.assertIn(value, self.console)
        self.assertNotIn("private-document-marker", self.console)
        self.assertIn("private-document-marker", self.log)
        self.assertIn("source-postflight] exit=0", self.log)
        self.assertIsNotNone(
            ET.fromstring(self.members["ctest.xml"]).find(".//failure")
        )

    def test_postflight_cannot_replace_primary(self):
        def workload(*args):
            self.pin.write_text(
                "print('working tree is not clean')\nraise SystemExit(4)\n"
            )
            self.failing_ctest(*args)

        self.drive(workload)
        for value in (self.console, self.log):
            self.assertLess(
                value.index("paired-tests exit=8"),
                value.index("source-postflight exit=4"),
            )
            self.assertIn("working tree is not clean", value)

    def test_only_postflight_red_is_still_red(self):
        self.drive(lambda *_: self.pin.write_text("raise SystemExit(4)\n"))
        self.assertIn("source-postflight exit=4", self.console)

    def test_preflight_blocks_work(self):
        self.pin.write_text("raise SystemExit(4)\n")
        self.drive(lambda *_: self.fail("paired work entered"))
        self.assertIn("source-preflight exit=4", self.console)
        self.assertNotIn("postflight", self.log)
        self.assertEqual(set(self.members), {"gate.txt"})

    def test_platform_refusal(self):
        self.drive(None, platform="linux")
        self.assertIn("use x64 Windows Python", self.console)
        self.assertNotIn("preflight", self.log)

    def test_command_never_started(self):
        self.drive(
            lambda a, w, g: g.run(
                "configure", self.root / "missing-private-tool", "secret"
            )
        )
        self.assertIn("configure exit=not-started", self.console)
        self.assertNotIn("missing-private-tool", self.console)
        self.assertNotIn("secret", self.console)

    def test_quiet_git_never_exports_blob_or_credentials(self):
        def workload(args, work, gate):
            gate.run(
                "peer-fetch",
                sys.executable,
                "-c",
                "import sys;print('raw-blob');print('Authentication failed for https://user:pw@private',file=sys.stderr);sys.exit(128)",
                "secret-argument",
                quiet=True,
            )

        self.drive(workload)
        self.assertIn("peer-fetch exit=128", self.console)
        for value in (self.log, self.console):
            self.assertIn("Authentication failed", value)
            for marker in ("raw-blob", "user:pw", "secret-argument"):
                self.assertNotIn(marker, value)

    def test_missing_peer_without_fetch(self):
        def workload(args, work, gate):
            gate.begin("peer-discovery")
            self.assertIsNone(
                gate.run(
                    "peer-discovery",
                    "git",
                    "-C",
                    self.root,
                    "cat-file",
                    "-e",
                    args.vccc + "^{commit}",
                    quiet=True,
                    probe=True,
                )
            )
            eridu.require(args.fetch_vccc, "pinned peer absent")

        self.drive(workload)
        self.assertIn("peer-discovery exit=128", self.console)
        self.assertIn("git -C <path> cat-file -e", self.console)

    def test_timeout_keeps_partial_transcript(self):
        def workload(args, work, gate):
            gate.run(
                "build",
                sys.executable,
                "-c",
                "import time;print('error C2065: private text', flush=True);time.sleep(30)",
                timeout=2,
            )

        self.drive(workload)
        self.assertIn("build exit=timeout", self.console)
        self.assertIn("error C2065", self.console)
        self.assertNotIn("private text", self.console)
        self.assertIn("private text", self.log)

    def test_malformed_xml_kept_without_leaking_text(self):
        def workload(args, work, gate):
            report = work / "ctest.xml"
            report.write_bytes(b"<malformed-private")
            gate.begin("junit-inventory")
            eridu.validate(report)

        self.drive(workload)
        self.assertIn("junit-inventory exit=n/a (ParseError)", self.console)
        self.assertNotIn("malformed-private", self.console)
        self.assertEqual(self.members["ctest.xml"], b"<malformed-private")

    def test_success_contract_with_fixture_inventory(self):
        def workload(args, work, gate):
            report = work / "ctest.xml"
            suite = ET.Element("testsuite")
            for name in sorted(eridu.TESTS):
                ET.SubElement(suite, "testcase", name=name, status="run")
            ET.ElementTree(suite).write(report)
            eridu.validate(report)

        self.drive(workload, expected=0)
        self.assertEqual(set(self.members), {"gate.txt", "ctest.xml"})
        self.assertIn("source-postflight] exit=0", self.log)

    def test_build_exit_8_is_not_attributed_to_ctest(self):
        def workload(args, work, gate):
            gate.run(
                "build",
                sys.executable,
                "-c",
                "import sys;print('fatal error LNK1104: private.obj');sys.exit(8)",
            )

        self.drive(workload)
        self.assertIn("build exit=8", self.console)
        self.assertIn("fatal error LNK1104", self.console)
        self.assertNotIn("private.obj", self.console)
        self.assertNotIn("paired-tests", self.log)

    def test_peer_staging_reads_only_pinned_blobs(self):
        def git(*args):
            return subprocess.check_output(["git", "-C", self.root, *args])

        git("init", "-q")
        git("config", "core.autocrlf", "false")
        source = self.root / "peer.cpp"
        source.write_bytes(b"private-committed-blob\n")
        git("add", source.name)
        git(
            "-c",
            "user.name=Fixture",
            "-c",
            "user.email=fixture@example.invalid",
            "-c",
            "commit.gpgsign=false",
            "commit",
            "-q",
            "-m",
            "fixture",
        )
        self.args.vccc = git("rev-parse", "HEAD").decode().strip()
        source.write_bytes(b"private-local-change")

        def workload(args, work, gate):
            dest = work / "peer"
            eridu.stage(gate, [source.name, "absent.cpp"], self.root, args.vccc, dest)

        self.drive(workload)
        self.assertIn(hashlib.sha256(b"private-committed-blob\n").hexdigest(), self.log)
        self.assertIn("peer-blob absent.cpp exit=128", self.console)
        self.assertNotIn("private-committed-blob", self.log)
        self.assertNotIn("private-local-change", self.log)
        self.assertEqual(source.read_bytes(), b"private-local-change")

    def test_port_failure_codes_without_payload(self):
        self.assertEqual(
            safe_tail(
                b"private Nanshe child exit=3221225477 expected=0 secret\n"
                b"NSH2 port rejected secret\nWinLocal.cpp(172) rejected, last Win32 status 109\n"
                b"Nanshe child exit=9 expected=7\n",
                eridu.TESTS,
            ),
            [
                "Nanshe child exit=3221225477 expected=0",
                "NSH2 port rejected",
                "WinLocal.cpp(172) rejected, last Win32 status 109",
            ],
        )

    def test_tail_is_bounded_and_allowlisted(self):
        raw = (
            b"\xff\x1b[2Junsafe\nsdp1.windows.secret (Failed)\n"
            + b"fatal error LNK1104: untrusted\n" * 4000
            + b"1 - sdp1.windows.restart (Timeout)\n"
        )
        tail = safe_tail(raw, eridu.TESTS)
        self.assertEqual(
            tail, ["fatal error LNK1104"] * 9 + ["sdp1.windows.restart Timeout"]
        )

    def test_exception_arguments_are_private(self):
        gate = Gate(eridu.TESTS)
        with contextlib.redirect_stdout(io.StringIO()), gate.capture():
            raise subprocess.CalledProcessError(1, "credential-bearing-command")
        self.assertNotIn("credential", gate.failures[0])


if __name__ == "__main__":
    unittest.main()
