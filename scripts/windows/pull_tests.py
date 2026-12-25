"""B07. Real file-only Git operations on throwaway repos. No active checkout update.
Windows runs cmd.exe. Else use the existing limited batch trace, never native credit.
"""

import contextlib
import hashlib
import io
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(HERE))
from nanshe_evidence_tests import launch

DIRECT = Path("scripts/windows/nanshe.bat")
ALIAS = Path("nanshe.bat")
DRIVER = Path("integration/nsh2_sdp1/qualify_b03.py")
BEFORE = "721cdafb36c2f4cee8471d841178e984378c2ada"
AFTER = "f699862db8fd8e375bcace71dea8ffbba5d44f70"


def git(root, *args):
    return subprocess.check_output(["git", "-C", root, *args], timeout=20, stderr=subprocess.PIPE)


def history():
    # Neither checkout changes. Prove the exact continuation position on the two committed blobs.
    def crlf(rev):
        data = git(ROOT, "show", rev + ":" + DIRECT.as_posix())
        return data.replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")

    a, b = map(crlf, (BEFORE, AFTER))
    pull = b' git -C "%NANSHE_ROOT%" pull --ff-only\r\n'
    offset = a.index(pull) + len(pull)
    if (
        offset != 8585
        or not a[offset:].startswith(b" exit /b %ERRORLEVEL%\r\n")
        or b[:offset].count(b"\n") != 136
        or not b[offset:].startswith(b's started.\r\n cmake -P "%~dp0b03_setup.cmake"\r\n')
    ):
        raise ValueError("unexpected historical bytes")
    print("PASS CRLF 721cdaf L155 -> f699862 L137 byte 8585 -> s started. -> cmake -P b03_setup.cmake")


class Local(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="Nanshe B07 ")
        self.addCleanup(temp.cleanup)
        self.tmp = Path(temp.name).resolve()
        self.repo = self.tmp / "spaces & (brackets) !"
        self.repo.mkdir()
        self.desktop = self.tmp / "Redirected Desktop"
        self.desktop.mkdir()
        self.env = {k: v for k, v in os.environ.items() if not k.upper().startswith("NANSHE_")}
        self.env.update(TEMP=str(self.tmp), NANSHE_ROOT=str(self.repo), ERRORLEVEL="89")
        for p in (
            DIRECT,
            ALIAS,
            DIRECT.with_name("prepare-nanshe.bat"),
            DIRECT.with_name("new_run_id.cmake"),
            DIRECT.with_name("package_evidence.cmake"),
        ):
            (self.repo / p).parent.mkdir(parents=True, exist_ok=True)
            (self.repo / p).write_bytes((ROOT / p).read_text().replace("\n", "\r\n").encode())
        # Keep failure archives away from the user's Desktop in every test.
        setup = DIRECT.with_name("b03_setup.cmake")
        text = (ROOT / setup).read_text()
        text = (
            text[: text.index("execute_process(COMMAND")]
            + f'set(folder "{self.desktop.as_posix()}")\nset(lookup_rc "0")\n'
            + text[text.index("if(NOT lookup_rc") :]
        )
        (self.repo / setup).write_text(text)
        for path in ("src/core/IEngine.h", "CMakeLists.txt"):
            (self.repo / path).parent.mkdir(parents=True, exist_ok=True)
            (self.repo / path).touch()
        git(self.repo, "init", "-q", "-b", "test")
        git(self.repo, "config", "core.autocrlf", "false")
        self.pin = self.save(self.repo)
        self.other = self.tmp / "local upstream"
        self.other.mkdir()
        git(self.other, "init", "-q", "-b", "test")
        git(self.other, "pull", "--ff-only", self.repo, "test")
        git(self.repo, "remote", "add", "origin", self.other)
        git(self.repo, "config", "branch.test.remote", "origin")
        git(self.repo, "config", "branch.test.merge", "refs/heads/test")

    def save(self, root):
        git(root, "add", "-A")
        git(
            root,
            "-c",
            "user.name=Fixture",
            "-c",
            "user.email=local@example.invalid",
            "commit",
            "--no-gpg-sign",
            "-qm",
            "local fixture",
        )
        return git(root, "rev-parse", "HEAD").decode().strip()

    def run_pull(self, entry, expected=0):
        rc, out = launch(self.repo, entry, ["pull"], self.env)
        print("pull", entry, "exit", rc, flush=True)
        self.assertEqual(rc, expected, out)
        self.assertNotIn("qualify_b03", out)
        self.assertNotIn("stage=launcher", out)
        self.assertNotIn("not recognized", out)
        self.assertNotIn("stage=driver", out)
        self.assertFalse(list(self.desktop.iterdir()))
        if expected != 3:
            self.assertIn("stage=pull ", out)
        return out

    def replace(self, entry, warn):
        path = self.other / DIRECT
        data = path.read_bytes()
        line = b' git -C "%NANSHE_ROOT%" pull --ff-only & exit /b\r\n'
        self.assertEqual(data.count(line), 1)
        after = data.index(line) + len(line)
        # The new script is valid on normal entry but poisons any stale byte-offset continuation.
        path.write_bytes(data[:after] + b" echo WRONG_CONTINUATION\r\n exit /b 67\r\n" + data[after:])
        tip = self.save(self.other)
        if warn:
            hook = self.repo / ".git/hooks/post-merge"
            hook.parent.mkdir(exist_ok=True)
            hook.write_bytes(b"#!/bin/sh\necho 'simulated .idx unlink warning' >&2\nexit 0\n")
            hook.chmod(0o700)
        out = self.run_pull(entry)
        self.assertNotIn("WRONG_CONTINUATION", out)
        self.assertEqual("simulated .idx unlink warning" in out, warn)
        self.assertEqual(git(self.repo, "rev-parse", "HEAD").decode().strip(), tip)
        self.assertEqual(path.read_bytes(), (self.repo / DIRECT).read_bytes())
        self.assertEqual(git(self.repo, "status", "--porcelain"), b"")
        self.assertNotIn("WRONG_CONTINUATION", self.run_pull(entry))

    def test_direct_replaced_and_current(self):
        self.replace(DIRECT, False)

    def test_alias_replaced_warning_and_current(self):
        self.replace(ALIAS, True)

    def test_dirty(self):
        (self.repo / "untracked").touch()
        self.run_pull(DIRECT, 3)

    def test_git_failure_preserves_code(self):
        git(self.repo, "remote", "set-url", "origin", self.tmp / "absent")
        proc = subprocess.run(
            ["git", "-C", self.repo, "pull", "--ff-only"], capture_output=True, timeout=20, check=False
        )
        self.assertNotEqual(proc.returncode, 0)
        self.run_pull(ALIAS, proc.returncode)
        self.assertEqual(git(self.repo, "rev-parse", "HEAD").decode().strip(), self.pin)

    def blocked(self, stage, child, action="qualify-b03"):
        old = {p: p.read_bytes() for p in self.desktop.iterdir()}
        rc, out = launch(self.repo, ALIAS, [action, self.pin], self.env)
        self.assertEqual(rc, 2, out)
        self.assertIn("stage=" + stage, out)
        self.assertIn("Verified Desktop ZIP", out)
        for p, data in old.items():
            self.assertEqual(p.read_bytes(), data)
        (archive,) = [p for p in self.desktop.glob("*.zip") if p not in old]
        self.assertIn(archive.as_posix(), out.replace("\\", "/"))
        side = Path(str(archive) + ".sha256")
        self.assertEqual(
            side.read_text(),
            hashlib.sha256(archive.read_bytes()).hexdigest() + "  " + archive.name + "\n",
        )
        with zipfile.ZipFile(archive) as z:
            self.assertIsNone(z.testzip())
            files = {Path(n).name: z.read(n) for n in z.namelist()}
        for line in files["checksums.sha256"].decode().splitlines():
            h, n = line.split("  ")
            self.assertEqual(hashlib.sha256(files[n]).hexdigest(), h)
        self.assertIn(b"outcome=BLOCKED", files["manifest.txt"])
        self.assertIn(self.pin.encode(), files["manifest.txt"])
        self.assertIn(("child_exit=" + child).encode(), files["console_output.txt"])
        return files

    def test_missing_driver(self):
        self.blocked("driver-missing", "not-run")
        self.assertIn(b"nanshe_native.py", self.blocked("driver-missing", "not-run", "evidence")["console_output.txt"])

    def test_missing_python(self):
        (self.repo / DRIVER).parent.mkdir(parents=True)
        (self.repo / DRIVER).touch()
        # A private PATH with only tools required for fallback.
        tools = self.tmp / "tools"
        tools.mkdir()
        if os.name == "nt":
            paths = [str(Path(shutil.which(k)).parent) for k in ("git", "cmake")]
            paths.append(str(Path(os.environ["SystemRoot"]) / "System32"))
        else:
            for k in ("git", "cmake"):
                (tools / k).symlink_to(shutil.which(k))
            paths = [str(tools)]
        self.env["PATH"] = os.pathsep.join(paths)
        self.assertIsNone(shutil.which("python", path=self.env["PATH"]))
        self.blocked("python-unavailable", "9009")
        (self.repo / DIRECT.with_name("nanshe_native.py")).touch()
        self.assertIn(b"nanshe_native.py", self.blocked("python-unavailable", "9009", "evidence")["console_output.txt"])

    def test_python_exit_two_no_driver_receipt(self):
        (self.repo / DRIVER).parent.mkdir(parents=True)
        (self.repo / DRIVER).write_text(
            'import sys\nprint("bootstrap failed",file=sys.stderr)\nsys.exit(2)\n'
        )
        shutil.copyfile(self.repo / DRIVER, self.repo / DIRECT.with_name("nanshe_native.py"))
        self.assertIn(b"bootstrap failed", self.blocked("python-startup", "2", "evidence")["startup.txt"])
        for _ in range(2):
            self.assertIn(b"bootstrap failed", self.blocked("python-startup", "2")["startup.txt"])


def isolated():
    for key in list(os.environ):
        if key.startswith("GIT_"):
            del os.environ[key]
    os.environ.update(
        GIT_ALLOW_PROTOCOL="file",
        GIT_CONFIG_GLOBAL=os.devnull,
        GIT_CONFIG_NOSYSTEM="1",
        GIT_NO_LAZY_FETCH="1",
        GIT_NO_REPLACE_OBJECTS="1",
        GIT_TERMINAL_PROMPT="0",
    )


def suite(stream):
    tests = unittest.defaultTestLoader.loadTestsFromTestCase(Local)
    result = unittest.TextTestRunner(stream=stream, verbosity=2).run(tests)
    return result.testsRun == 7 and not result.skipped and result.wasSuccessful()


def witness(pin):
    # Run only the disposable pull/bootstrap regression. Never qualify B03 here.
    sys.path.insert(0, str(ROOT / "integration/nsh2_sdp1"))
    import qualify_b03 as q
    from gate_diagnostics import Gate, require
    from gate_evidence import retain_bundle, sha

    gate = Gate({})
    log = io.StringIO()
    meta = {
        "scope": "B07 launcher only",
        "expected": pin if re.fullmatch("[0-9a-f]{40}", pin) else "invalid",
        "platform": sys.platform,
        "native_endpoint": "NOT_RUN",
    }
    dest = None
    blocked = []

    def status():
        return "RED" if gate.failures else "BLOCKED" if blocked else "PASS"

    def contents():
        report = dict(meta, result=status(), blocked=blocked, errors=gate.failures)
        return {
            "manifest.json": json.dumps(report, indent=2).encode(),
            "gate.txt": (log.getvalue() + "\n" + status() + "\n").encode(),
        }

    def verify():
        head = git(ROOT, "log", "-1", "--format=%H %T").decode().split()
        meta["observed"], meta["tree"] = head
        if head[0] != pin:
            raise q.Missing("unexpected source pin")
        hashes = {}
        for path in (
            ALIAS,
            DIRECT,
            DIRECT.with_name("prepare-nanshe.bat"),
            DIRECT.with_name("pull_tests.py"),
            DIRECT.with_name("nanshe_evidence_tests.py"),
            DIRECT.with_name("package_evidence.cmake"),
            DIRECT.with_name("b03_setup.cmake"),
            DIRECT.with_name("new_run_id.cmake"),
            DRIVER,
            DIRECT.with_name("nanshe_evidence_inputs.py"),
            *(
                DRIVER.with_name(name + ".py")
                for name in (
                    "gate_evidence",
                    "gate_diagnostics",
                    "gate_privacy",
                    "b03_desktop",
                    "b03_sources",
                    "eridu",
                )
            ),
        ):
            committed = git(ROOT, "show", pin + ":" + path.as_posix())
            require(
                (ROOT / path).read_bytes().replace(b"\r\n", b"\n") == committed, "launcher input changed"
            )
            hashes[path.as_posix()] = sha(committed)
        meta["blobs"] = hashes

    with contextlib.redirect_stdout(log), gate.capture():
        try:
            gate.begin("known-folder", "SHGetKnownFolderPath")
            dest = q.desktop()
            gate.begin("prerequisites", "locate local cmd.exe, Git, Python and CMake")
            for tool in ("cmd.exe", "git", "python", "cmake"):
                if not shutil.which(tool):
                    raise q.Missing("tool unavailable " + tool)
            gate.begin("source", "verify local HEAD and launcher inputs")
            verify()
            data = gate.run(
                "pull-regression", sys.executable, "-I", "-B", HERE / "pull_tests.py", timeout=180
            )
            require(
                b"Ran 7 tests in " in data and data.splitlines()[-1:] == [b"OK"],
                "missing seven-case regression summary",
            )
            meta["cases"] = 7
            gate.begin("postflight", "verify unchanged source")
            verify()
        except q.Missing as exc:
            blocked.append(f"BLOCKED stage={gate.stage} command={gate.command} exit=n/a {exc}")
            print(blocked[-1])
    pair, folder = retain_bundle(
        dest, "launcher", gate, contents, family="Nanshe-B07", retry_in_place=True
    )
    print(log.getvalue())
    print("B07 launcher", status(), "Nanshe endpoint NOT_RUN")
    if pair:
        print("Verified ZIP", pair[0], "\nSHA-256 file", pair[1], "\nSHA-256", pair[2])
        print("Attach only the ZIP. Nothing was uploaded.")
    else:
        print("No verified archive. Recovery:", folder)
    return {"PASS": 0, "BLOCKED": 2, "RED": 1}[status()]


if __name__ == "__main__":
    isolated()
    print(
        "Windows cmd.exe"
        if os.name == "nt"
        else "Linux dispatcher trace with real Git, Python and CMake"
    )
    if len(sys.argv) == 3 and sys.argv[1] == "--witness":
        sys.exit(witness(sys.argv[2]))
    if sys.argv[1:] == ["--history"]:
        history()
    elif sys.argv[1:]:
        raise SystemExit("unknown arguments")
    sys.exit(0 if suite(sys.stdout) else 1)
