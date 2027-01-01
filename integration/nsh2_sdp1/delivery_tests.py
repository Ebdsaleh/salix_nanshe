"""Drive the actual eridu.py CLI in disposable repos. No native acceptance credit."""

import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET
import zipfile
from pathlib import Path

import eridu

# Isolated startup for the test subprocess only. Neither fake platform
# admission nor any fault injection is a shipping driver option.
STARTUP = r"""
import os, sys, tempfile, uuid
from pathlib import Path
sys.path.insert(0, str(Path(sys.argv[0]).resolve().parent))
import eridu, gate_evidence, gate_diagnostics
os.environ.pop("PYTHONPATH", None)
case = os.environ["SAMPLE_CASE"]
sys.platform = "win32"
if case == "workspace":
    def unavailable(*a, **k):
        raise PermissionError(13, "private-exception-marker")
    tempfile.TemporaryDirectory = unavailable
if case == "collision":
    real = uuid.uuid4
    names = iter([uuid.UUID(int=0), uuid.UUID(int=1 << 124)])
    uuid.uuid4 = lambda: next(names, real())
if case.startswith(("archive-", "sidecar-")) or case == "permanent":
    write = gate_evidence.write_new
    def fault(path, data, rollback):
        if path.parent.name == "Desktop" or case == "permanent":
            target = "sidecar" if path.suffix == ".sha256" else "archive"
            if case in (target + "-create", "permanent"):
                raise PermissionError(13, "private-exception-marker")
            if case == "archive-manifest" and target=="archive":
                data = data.replace(b'"sha256":',b'"broken":')
            if case == target + "-verify":
                data = b"damaged"
        write(path, data, rollback)
    gate_evidence.write_new = fault
if case == "buried":
    original = gate_diagnostics.Gate.run
    def buried(self, stage, *args, **kwargs):
        try:
            return original(self,stage,*args,**kwargs)
        finally:
            if stage=="paired-tests":
                self.tail = []  # The failure fell outside the console excerpt.
    gate_diagnostics.Gate.run = buried
if case in ("timeout", "interrupt"):
    original = gate_diagnostics.Gate.run
    def child(self, stage, *args, **kwargs):
        if stage == "configure":
            script = "import sys,time; print('partial stdout',flush=True); print('error C2065: partial stderr',file=sys.stderr,flush=True); time.sleep(30)"
            if case == "interrupt":
                import threading, signal
                interrupt = (lambda: os.kill(os.getpid(), signal.SIGINT)) if os.name=="posix" else __import__("_thread").interrupt_main
                threading.Timer(0.5, interrupt).start()
            return original(self, stage, sys.executable, "-c", script, timeout=1.5)
        return original(self,stage,*args,**kwargs)
    gate_diagnostics.Gate.run = child
"""

SAMPLE = r"""
import os, sys
print("fixture stdout retained")
print("fixture stderr retained", file=sys.stderr)
print("Authorization: Bearer token-marker-1001")
print("https://user:uri-marker-1002@example.invalid/x")
print("api_key=key-marker-1003")
print("-DAPI_KEY:STRING=key-marker-1007")
print("/DSECRET=key-marker-1008")
print(os.environ["SAMPLE_SECRET"])
print("-----BEGIN PRIVATE KEY-----\nkey-marker-1004\n-----END PRIVATE KEY-----")
print("Cookie: session=cookie-marker-1005")
if os.environ["SAMPLE_CASE"] == "long":
    print("start of diagnostic")
    print("harmless row of output\n"*4000)
    print("end of diagnostic")
if os.environ["SAMPLE_CASE"] in ("ctest","buried"):
    print("WinPair.cpp(67) rejected, last Win32 status 5")
    sys.exit(2)
"""
MARKERS = (
    "token-marker",
    "uri-marker",
    "key-marker",
    "cookie-marker",
    "value-marker",
    "private-exception-marker",
    "argument-marker",
)


def repository(root):
    def git(*args):
        return subprocess.check_output(["git", "-C", root, *args], text=True).strip()

    git("init", "-q")
    git("config", "core.autocrlf", "false")
    git("add", ".")
    git(
        "-c",
        "user.name=Fixture",
        "-c",
        "user.email=fixture@example.invalid",
        "-c",
        "commit.gpgsign=false",
        "commit",
        "-qm",
        "Disposable harness fixture",
    )
    return git("rev-parse", "HEAD"), git("rev-parse", "HEAD^{tree}")


class Delivery(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory(prefix="B02 CLI ")
        cls.addClassCleanup(temp.cleanup)
        cls.root = Path(temp.name)
        cls.peer = cls.root / "VirtualCompanyCommandCentre"
        for name in eridu.PEER:
            out = cls.peer / name
            out.parent.mkdir(parents=True, exist_ok=True)
            out.write_text("fixture not compiled\n")
        cls.vccc, cls.vtree = repository(cls.peer)
        src = cls.root / "Nanshe"
        here = src / "integration/nsh2_sdp1"
        here.mkdir(parents=True)
        for name in (
            "eridu.py",
            "gate_evidence.py",
            "gate_diagnostics.py",
            "gate_privacy.py",
            "gate_tests.py",
        ):
            shutil.copyfile(eridu.HERE / name, here / name)
        cls.driver = here / "eridu.py"
        pin = Path("scripts/windows/nanshe_source_pin.py")
        (src / pin).parent.mkdir(parents=True)
        shutil.copyfile(eridu.ROOT / pin, src / pin)
        # Real Git, CMake, Ninja, CTest and JUnit. Inert hash inputs only.
        (here / "sample.py").write_text(SAMPLE)
        (here / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.22)\nproject(DELIVERY_FIXTURE NONE)\n"
            'enable_testing()\nmessage(STATUS "SYNTHETIC HARNESS TEST ONLY")\n'
            'if("$ENV{SAMPLE_CASE}" STREQUAL "config")\n'
            'message(FATAL_ERROR "fixture configuration failure")\nendif()\n'
            "foreach(name packet_vectors nanshe-packet packet_witness packet_pair)\n"
            'file(WRITE "${CMAKE_BINARY_DIR}/${name}.exe" "inert fixture metadata")\nendforeach()\n'
            + "".join(
                f'add_test(NAME {name} COMMAND "{Path(sys.executable).as_posix()}" '
                '"${CMAKE_CURRENT_SOURCE_DIR}/sample.py")\n'
                if name == "sdp1.windows.vccc"
                else f'add_test(NAME {name} COMMAND "${{CMAKE_COMMAND}}" -E true)\n'
                for name in sorted(eridu.TESTS)
            )
        )
        cls.sha, cls.tree = repository(src)
        (cls.root / "sitecustomize.py").write_text(STARTUP)

    def drive(self, case, code=1):
        home = self.root / ("home folder " + case)
        desktop = home / "Desktop"
        desktop.mkdir(parents=True)
        if case == "collision":
            prior = desktop / f"Nanshe-B02-{self.sha[:7]}-0000000000.zip"
            orphan = desktop / f"Nanshe-B02-{self.sha[:7]}-1000000000.zip.sha256"
            prior.write_bytes(b"prior evidence")
            orphan.write_bytes(b"prior digest")
        env = dict(
            os.environ,
            PYTHONPATH=str(self.root),
            PYTHONDONTWRITEBYTECODE="1",
            PYTHONIOENCODING="utf-8",
            HOME=str(home),
            USERPROFILE=str(home),
            TMPDIR=str(home),
            TEMP=str(home),
            TMP=str(home),
            SAMPLE_CASE=case,
            SAMPLE_SECRET="value-marker-1006",
            GIT_ALLOW_PROTOCOL="file",
            GIT_TERMINAL_PROMPT="0",
            GIT_CONFIG_NOSYSTEM="1",
            GIT_CONFIG_GLOBAL=os.devnull,
        )
        args = [self.sha, self.vccc, "--vccc-root", str(self.peer)]
        if case == "pass":
            args = [
                self.sha,
                self.vccc,
                "--fetch-vccc",
            ]  # Already present, network disabled.
        if case == "peer":
            args = [self.sha, "0" * 40, "--fetch-vccc"]
        if case == "identity":
            args[0] = "0" * 40
        if case == "invalid":
            args[0] = "argument-marker"
        if case == "usage":
            args = ["--argument-marker"]
        if case in ("invalid", "usage", "platform"):
            env.pop("PYTHONPATH")  # Unmodified startup and real host.
        run = subprocess.run(
            [sys.executable, "-B", self.driver, *args],
            check=False,
            cwd=self.driver.parents[2],
            env=env,
            stdin=subprocess.DEVNULL,
            capture_output=True,
            timeout=35,
        )
        self.output = (run.stdout + run.stderr).decode("utf-8")
        self.assertEqual(run.returncode, code, self.output)
        self.assertNotIn("Traceback", self.output)
        for marker in MARKERS:
            self.assertNotIn(marker, self.output)
        if case == "permanent":
            self.assertNotIn("Verified ZIP:", self.output)
            self.assertNotIn("Attach just", self.output)
            self.assertNotIn(eridu.PASS, self.output)
            self.assertFalse(list(home.rglob("*.zip")))
            (folder,) = home.glob("Nanshe-recovery-*")
            self.assertIn(str(folder), self.output)
            self.assertIn("archive-create", (folder / "gate.txt").read_text())
            self.assertTrue((folder / "ctest.xml").is_file())
            return
        outputs = list(home.rglob("*.zip"))
        sides = list(home.rglob("*.zip.sha256"))
        if case == "collision":
            self.assertEqual(prior.read_bytes(), b"prior evidence")
            self.assertEqual(orphan.read_bytes(), b"prior digest")
            outputs.remove(prior)
            sides.remove(orphan)
        self.assertEqual(len(outputs), 1, self.output)
        (archive,) = outputs
        side = Path(str(archive) + ".sha256")
        self.assertEqual(sides, [side])
        digest = hashlib.sha256(archive.read_bytes()).hexdigest()
        self.assertEqual(
            side.read_bytes(), f"{digest}  {archive.name}\n".encode("ascii")
        )
        for value in (
            str(archive.resolve()),
            str(side.resolve()),
            digest,
            "File Explorer",
            "File name",
            "Attach just the ZIP",
            "Nothing was uploaded",
        ):
            self.assertIn(value, self.output)
        with zipfile.ZipFile(archive) as z:
            self.assertIsNone(z.testzip())
            self.members = {name: z.read(name) for name in z.namelist()}
            record = json.loads(z.comment)
            self.assertEqual(
                record["files"],
                {
                    name: {"bytes": len(buf), "sha256": hashlib.sha256(buf).hexdigest()}
                    for name, buf in self.members.items()
                },
            )
            self.assertEqual(len(z.namelist()), len(self.members))
            for marker in MARKERS:
                self.assertNotIn(
                    marker.encode(), z.comment + b"".join(self.members.values())
                )
        self.log = self.members["gate.txt"].decode()
        self.assertIn("Driver SHA-256", self.log)
        self.assertIn("Host ", self.log)
        if code == 0:
            self.assertEqual(self.log.splitlines()[-1], eridu.PASS)
            self.assertIn(eridu.PASS, self.output)
        else:
            self.assertIn("RED stage=", self.output)
            self.assertIn("RED stage=", self.log)
            self.assertNotIn(eridu.PASS, self.output + self.log)
        return archive

    def test_success_and_sanitized_junit(self):
        self.drive("pass", 0)
        self.assertEqual(set(self.members), {"gate.txt", "ctest.xml"})
        self.assertIn(f"Nanshe {self.sha} {self.tree}", self.log)
        self.assertIn(f"VCCC {self.vccc} {self.vtree}", self.log)
        for marker in (
            "fixture stdout retained",
            "fixture stderr retained",
            "[REDACTED]",
        ):
            self.assertIn(marker, self.log)
            self.assertIn(marker.encode(), self.members["ctest.xml"])
        self.assertEqual(
            len(ET.fromstring(self.members["ctest.xml"]).findall(".//testcase")), 11
        )
        for stage in (
            "git-version",
            "cmake-version",
            "ctest-version",
            "ninja-version",
            "source-postflight",
        ):
            self.assertIn(stage + "] exit=0", self.log)

    def test_real_failed_ctest(self):
        self.drive("ctest")
        self.assertIn("Failed or incomplete CTests: sdp1.windows.vccc", self.output)
        for value in (
            "paired-tests exit=8",
            "sdp1.windows.vccc Failed",
            "last Win32 status 5",
            "ctest --test-dir",
        ):
            self.assertIn(value, self.output)
        self.assertIsNotNone(
            ET.fromstring(self.members["ctest.xml"]).find(".//failure")
        )
        self.assertIn("source-postflight] exit=0", self.log)

    def test_retention_beyond_console_window(self):
        self.drive("long", 0)
        self.assertIn("start of diagnostic", self.log)
        self.assertIn("end of diagnostic", self.log)
        self.assertEqual(self.log.count("harmless row of output"), 4000)
        self.assertNotIn("harmless row of output", self.output)

    def test_buried_failure_recovered_from_xml(self):
        self.drive("buried")
        self.assertIn("paired-tests exit=8", self.output)
        self.assertIn("Failed or incomplete CTests: sdp1.windows.vccc", self.output)
        self.assertIn("last Win32 status 5", self.log)

    def test_configuration_red(self):
        self.drive("config")
        self.assertIn("configure exit=1", self.output)
        self.assertIn("CMake Error", self.output)
        self.assertIn("fixture configuration failure", self.log)

    def test_missing_peer_fetch_refusal_offline(self):
        self.drive("peer")
        self.assertIn("peer-fetch exit=128", self.output)
        self.assertIn("git -C <path> fetch", self.output)
        self.assertIn("source-postflight] exit=0", self.log)

    def test_wrong_identity(self):
        self.drive("identity")
        self.assertIn("source-preflight exit=4", self.output)
        self.assertIn("is not the pinned candidate", self.output)
        self.assertNotIn("paired-tests", self.log)

    def test_usage_and_invalid_pin(self):
        for case in ("usage", "invalid"):
            with self.subTest(case=case):
                self.drive(case, 2)
                self.assertIn("stage=arguments", self.output)

    def test_workspace_setup(self):
        self.drive("workspace")
        self.assertIn("stage=workspace", self.output)

    def test_real_host_refusal(self):
        if sys.platform != "win32":
            self.drive("platform")
            self.assertIn("stage=platform", self.output)

    def test_timeout_and_partial_streams(self):
        self.drive("timeout")
        self.assertIn("configure exit=timeout", self.output)
        self.assertIn("partial stdout", self.log)
        self.assertIn("partial stderr", self.log)

    def test_interrupted_child(self):
        self.drive("interrupt", 130)
        self.assertIn("configure exit=interrupted", self.output)
        self.assertIn("partial stdout", self.log)
        self.assertIn("partial stderr", self.log)
        self.assertIn("source-postflight] exit=0", self.log)

    def test_collision_including_orphan_sidecar(self):
        self.drive("collision", 0)

    def test_creation_and_readback_recover_without_retrying_tests(self):
        for case in (
            "archive-create",
            "archive-manifest",
            "sidecar-create",
            "archive-verify",
            "sidecar-verify",
        ):
            with self.subTest(case=case):
                path = self.drive(case)
                self.assertIn(
                    "stage="
                    + ("archive-verify" if case == "archive-manifest" else case),
                    self.output,
                )
                self.assertNotEqual(path.parent.name, "Desktop")
                self.assertEqual(self.log.count("> [paired-tests]"), 1)
                self.assertIn("ctest.xml", self.members)

    def test_total_archive_failure(self):
        self.drive("permanent")


if __name__ == "__main__":
    unittest.main()
