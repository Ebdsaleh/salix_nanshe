"""Exercise both shipped .bat entrypoints. Windows uses cmd.exe. Else a limited trace.

The trace interprets only instructions on the actual dispatch paths.
Unknown commands are fatal. It cannot certify cmd.exe parsing or Windows APIs.
All child Python, CMake, Git and archive operations use real local processes/files.
"""

import hashlib
import json
import os
import re
import shutil
import subprocess
import tempfile
import unittest
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
WIN = Path("scripts/windows")
INT = Path("integration/nsh2_sdp1")
REF = "refs/remotes/origin/test"
RUN = "NANSHE-20261225-204019-56c72f4d"
OLD = "2ad21f9beff00b0b1854d958d3ce483b043b595c"
ORIGINAL = "Nanshe-B02-2ad21f9-d5d19cb9b2.zip"
VCCC = "ec21c71cb4cdb225d0c277375cfff878b54509f8"


def digest(data):
    return hashlib.sha256(data).hexdigest()


def launch(root, entry, args, env):
    if os.name == "nt":
        run = subprocess.run(
            [os.environ["COMSPEC"], "/d", "/v:off", "/c", str(entry), *args],
            cwd=root,
            env=env,
            capture_output=True,
            timeout=90,
            check=False,
        )
        return run.returncode, (run.stdout + run.stderr).decode("utf-8", "replace")
    return trace(root, root / entry, args, dict(env))


def trace(root, script, args, env):
    lines = script.read_text().splitlines()
    labels = {s.strip(): i + 1 for i, s in enumerate(lines) if s.startswith(":")}
    argv = [str(script), *args, "", "", ""]
    env["CD"] = str(root)
    env.setdefault("TEMP", tempfile.gettempdir())
    env["RANDOM"] = str(int.from_bytes(os.urandom(2), "little"))
    env["ERRORLEVEL"] = "0"
    out = ""
    pc = 0
    for _ in range(150):
        line = lines[pc].strip().removeprefix("@")
        pc += 1
        if not line or line.startswith(("rem ", "echo off", "setlocal ")):
            continue
        line = line.replace("%~dp0", str(script.parent) + "/").replace("\\", "/")
        line = re.sub(r"%~([123])", lambda m: argv[int(m[1])], line)
        line = re.sub(r"%(\w+)%", lambda m: env.get(m[1], ""), line)
        alias = re.fullmatch(r'"([^"]+)" %\*', line)
        if alias:
            return trace(root, Path(alias[1]), args, env)
        if line == "if errorlevel 1 exit /b 2":
            if int(env["ERRORLEVEL"]) >= 1:
                return 2, out
            continue
        while line.startswith("if "):
            m = re.fullmatch(
                r'if (/I )?(not )?(?:"([^"]*)"=="([^"]*)"|exist "([^"]+)"|defined (\w+)) (.*)',
                line,
            )
            if not m:
                raise AssertionError(line)
            if m[5]:
                ok = Path(m[5]).exists()
            elif m[6]:
                ok = bool(env.get(m[6]))
            else:
                ok = m[3].lower() == m[4].lower() if m[1] else m[3] == m[4]
            line = m[7] if ok != bool(m[2]) else ""
        if not line:
            continue
        if line.startswith("goto "):
            pc = labels[line[5:]]
        elif line.startswith('set "'):
            k, v = line[5:-1].split("=", 1)
            env[k] = v
        elif line.startswith("echo "):
            out += line[5:].replace("^", "") + "\n"
        elif line == 'call "' + str(script.parent) + '/prepare-nanshe.bat"':
            # The portable trace models the successful prepare boundary only.
            assert (root / "src/core/IEngine.h").exists()
            assert (root / "CMakeLists.txt").exists()
            assert Path(git(root, "rev-parse", "--show-toplevel")).resolve() == root.resolve()
            env["NANSHE_ROOT"] = str(root)
            env["ERRORLEVEL"] = "0"
        elif line.startswith("for /f ") and "status --porcelain" in line:
            assert line == f"""for /f "delims=" %%S in ('git -C "{root}" status --porcelain ^|^| echo STATUS_FAILED') do ("""
            proc = subprocess.run(["git","-C",root,"status","--porcelain"],capture_output=True,env=env,check=False,timeout=15)
            if proc.returncode == 0 and not proc.stdout:
                while lines[pc].strip() != ")":
                    pc += 1
                pc += 1
        elif line == f'git -C "{root}" pull --ff-only & exit /b':
            # The return is already parsed before Git replaces the file.
            proc = subprocess.run(["git","-C",root,"pull","--ff-only"],capture_output=True,env=env,check=False,timeout=45)
            return proc.returncode, out + (proc.stdout+proc.stderr).decode("utf-8","replace")
        elif line.startswith('mkdir "'):
            try:
                Path(line[7:-1]).mkdir()
                env["ERRORLEVEL"] = "0"
            except OSError:
                env["ERRORLEVEL"] = "1"
        elif line.startswith(('del /q "', 'rd "')):
            scratch = Path(env["NANSHE_B03_BOOT"])
            assert scratch.parent == Path(env["TEMP"]) and scratch.name.startswith("Nanshe-launch-")
            if line.startswith("del "):
                for name in ("handled", "startup.txt"):
                    (scratch / name).unlink()
            else:
                scratch.rmdir()
        elif line.startswith("exit /b "):
            return int(line[8:]), out
        elif m := re.fullmatch(r'cmake -P "([^"]+/b03_setup[.]cmake)"', line):
            child = subprocess.run(["cmake", "-P", m[1]], cwd=root, env=env, capture_output=True, timeout=60, check=False)
            env["ERRORLEVEL"] = str(child.returncode)
            out += (child.stdout + child.stderr).decode("utf-8", "replace")
        elif m := re.fullmatch(r'python -I -B "([^"]+)" 2>"([^"]+)"', line):
            with open(m[2],"wb") as err:
                try:
                    child = subprocess.run(["python", "-I", "-B", m[1]], cwd=root,env=env,
                                           stdout=subprocess.PIPE,stderr=err,timeout=90,check=False)
                    env["ERRORLEVEL"] = str(child.returncode)
                    out += child.stdout.decode("utf-8","replace")
                except FileNotFoundError:
                    env["ERRORLEVEL"]="9009"
                    err.write(b"python unavailable")
        elif m := re.fullmatch(r'python -I -B "([^"]+)"', line):
            child = subprocess.run(
                ["python", "-I", "-B", m[1]],
                cwd=root,
                env=env,
                capture_output=True,
                timeout=90,
                check=False,
            )
            env["ERRORLEVEL"] = str(child.returncode)
            out += (child.stdout + child.stderr).decode("utf-8", "replace")
        else:
            raise AssertionError("unexpected launcher instruction " + line)
    raise AssertionError("batch did not return")


def git(repo, *args):
    return (
        subprocess.check_output(["git", "-C", repo, *args], stderr=subprocess.PIPE)
        .decode()
        .strip()
    )


def commit(repo):
    git(repo, "add", "-A")
    git(
        repo,
        "-c",
        "user.name=Fixture",
        "-c",
        "user.email=fixture@example.invalid",
        "commit",
        "--no-gpg-sign",
        "-qm",
        "fixture",
        "--allow-empty",
    )
    return git(repo, "rev-parse", "HEAD")


# Installed only in a disposable dependency copy, never in the collector.
# Exercise child and storage failure boundaries without changing either launcher.
FAULTS = r"""
import sys, subprocess, gate_diagnostics
case=os.environ["FIXTURE"]
if case=="collision":
    fresh=uuid.uuid4
    proposed=iter([uuid.UUID(int=0),uuid.UUID(int=1<<124)])
    uuid.uuid4=lambda:next(proposed,fresh())
if case in ("exit8","timeout","interrupt"):
    original=gate_diagnostics.Gate.run
    def fail(self,stage,*args,**kwargs):
        if stage=="git-version":
            if case=="interrupt":
                self.begin(stage,"git --version")
                raise KeyboardInterrupt
            child='import time,sys; print("stdout retained",flush=True); print("error C1234 token=private-marker",file=sys.stderr,flush=True); '
            child+= 'sys.exit(8)' if case=="exit8" else 'time.sleep(30)'
            return original(self,stage,sys.executable,"-c",child,timeout=2)
        return original(self,stage,*args,**kwargs)
    gate_diagnostics.Gate.run=fail
if case in ("archive-create","archive-verify","sidecar-verify","permanent"):
    writer=write_new
    def write_new(path,data,rollback):
        if case=="permanent" or (case=="archive-create" and path.parent.name=="Desktop"):
            raise PermissionError(13,"private-marker")
        if path.parent.name=="Desktop" and ((case=="archive-verify" and path.suffix==".zip") or
                                         (case=="sidecar-verify" and path.suffix==".sha256")):
            data=b"wrong"
        writer(path,data,rollback)
if case in ("postflight","ambiguous"):
    original=gate_diagnostics.Gate.run
    def changed(self,stage,*args,**kwargs):
        result=original(self,stage,*args,**kwargs)
        if stage=="postflight-HEAD":
            return os.environ["WRONG_HEAD"].encode()
        if stage=="revision" and case=="ambiguous":
            return result+b"0"*40+b"\n"
        return result
    gate_diagnostics.Gate.run=changed
if case=="guard":
    def monitor(event,args):
        if event in ("socket.connect","socket.getaddrinfo","os.system"):
            raise AssertionError("network or shell")
        if event=="subprocess.Popen":
            import shlex
            cmd=shlex.split(args[1],posix=False) if isinstance(args[1],str) else list(map(str,args[1]))
            if cmd[1:]==["--version"] and cmd[0] in ("git","cmake","ctest","ninja"):
                return
            if cmd[:4]!=["git","-c","core.fsmonitor=false","-C"] or cmd[5] not in (
                    "rev-parse","merge-base","cat-file","status") or os.environ.get("GIT_ALLOW_PROTOCOL")!="":
                raise AssertionError("unexpected process")
    sys.addaudithook(monitor)
"""


class Launcher(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="Nanshe launcher ")
        self.addCleanup(tmp.cleanup)
        self.home = Path(tmp.name).resolve()
        self.desktop = self.home / "Desktop"
        self.desktop.mkdir()
        self.repo = self.home / "local Nanshe"
        self.peer = self.home / "VirtualCompanyCommandCentre"
        self.env = {
            k: v
            for k, v in os.environ.items()
            if not k.upper().startswith(("NANSHE", "NANSH_", "VCCC", "GIT_"))
        }
        self.env.update(
            HOME=str(self.home),
            USERPROFILE=str(self.home),
            LOCALAPPDATA=str(self.home / "local"),
            TMPDIR=str(self.home),
            TMP=str(self.home),
            TEMP=str(self.home),
            API_TOKEN="private-marker",
        )
        for path in (self.repo, self.peer):
            path.mkdir()
            git(path, "init", "-q")
        self.parent = commit(self.repo)
        self.pin = commit(self.peer)
        for path in [
            Path("nanshe.bat"),
            WIN / "nanshe.bat",
            WIN / "nanshe_evidence.py",
            WIN / "nanshe_evidence_inputs.py",
            *(
                INT / f
                for f in (
                    "gate_privacy.py",
                    "gate_diagnostics.py",
                    "gate_evidence.py",
                    "eridu.py",
                )
            ),
        ]:
            (self.repo / path).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(ROOT / path, self.repo / path)
        self.pair = self.repo / WIN / "b02_pairing.json"
        pin = json.loads((ROOT / WIN / self.pair.name).read_bytes())
        self.assertEqual(pin["commit"], VCCC)
        pin.update(commit=self.pin, tree=git(self.peer, "rev-parse", "HEAD^{tree}"))
        self.pair.write_text(json.dumps(pin))
        self.seal()

    def seal(self):
        self.head = commit(self.repo)
        self.tree = git(self.repo, "rev-parse", "HEAD^{tree}")
        git(self.repo, "update-ref", REF, self.head)

    def inject(self, name):
        self.env["FIXTURE"] = name
        shutil.copyfile(
            ROOT / INT / "gate_evidence.py", self.repo / INT / "gate_evidence.py"
        )
        with (self.repo / INT / "gate_evidence.py").open("a") as f:
            f.write(FAULTS)
        self.seal()

    def snapshot(self):
        return [
            git(r, *cmd)
            for r in (self.repo, self.peer)
            for cmd in (
                ("show-ref",),
                ("status", "--porcelain"),
                ("worktree", "list", "--porcelain"),
                ("reflog",),
            )
        ]

    def collect(self, *args, code=0, entry=Path("nanshe.bat"), recovery=False):
        state = self.snapshot()
        rc, self.console = launch(self.repo, entry, ["collect-evidence", *args], self.env)
        self.assertEqual(state, self.snapshot())
        self.assertEqual(rc, code, self.console)
        self.assertIn(
            "NANSHE EVIDENCE " + {0: "PASS", 1: "RED", 2: "BLOCKED", 130: "RED"}[code],
            self.console,
        )
        self.assertIn("NATIVE_RED", self.console)
        self.assertIn("B02 endpoint / VCCC pairing: NOT RUN", self.console)
        if recovery:
            self.assertNotIn("Verified ZIP:", self.console)
            folder = Path(self.console.split("Local diagnostics: ")[1].splitlines()[0])
            self.members = {
                p.relative_to(folder).as_posix(): p.read_bytes()
                for p in folder.rglob("*")
                if p.is_file()
            }
            manifest = json.loads(self.members.pop("manifest.json"))
        else:
            self.assertIn("Verified ZIP: ", self.console)
            self.path = Path(self.console.split("Verified ZIP: ")[1].splitlines()[0])
            side = Path(str(self.path) + ".sha256")
            self.assertIn("Verified SHA-256 file: " + str(side), self.console)
            self.assertIn("Attach only the ZIP", self.console)
            self.assertTrue(
                self.path.is_absolute() and self.path.is_relative_to(self.home)
            )
            self.assertEqual(
                side.read_bytes(),
                (
                    digest(self.path.read_bytes()) + "  " + self.path.name + "\n"
                ).encode(),
            )
            with zipfile.ZipFile(self.path) as z:
                self.assertIsNone(z.testzip())
                self.members = {name: z.read(name) for name in z.namelist()}
                self.assertEqual(len(self.members), len(z.namelist()))
                manifest = json.loads(z.comment)
        self.assertEqual(manifest["format"], "Nanshe-B02-evidence-v1")
        self.assertEqual(
            manifest["files"],
            {
                k: {"bytes": len(v), "sha256": digest(v)}
                for k, v in self.members.items()
            },
        )
        self.log = self.members["gate.txt"].decode()
        self.assertIn(
            "Collection " + {0: "PASS", 1: "RED", 2: "BLOCKED", 130: "RED"}[code],
            self.log,
        )
        self.assertNotIn(
            b"private-marker", b"".join(self.members.values()) + self.console.encode()
        )
        return self.console

    def saved(self, original=True):
        head, peer = (OLD, VCCC) if original else (self.head, self.pin)
        p = self.desktop / (
            ORIGINAL if original else f"Nanshe-B02-{head[:7]}-abcdef0123.zip"
        )
        with zipfile.ZipFile(p, "x") as z:
            z.writestr(
                "gate.txt",
                f"Nanshe {head} VCCC {peer}\r\n> ctest -V\r\nAuthorization: Bearer private-marker\r\nRED command failed with exit 8\r\n",
            )
            z.writestr(
                "ctest.xml",
                b'<testsuite><testcase name="sdp1.windows.vccc" status="run"><failure>token=private-marker</failure></testcase></testsuite>',
            )
        Path(str(p) + ".sha256").write_bytes(
            (digest(p.read_bytes()) + "  " + p.name + "\n").encode()
        )
        return p

    def history(self, status=0, marked=True, package=True):
        root = self.desktop / "SalixNanshe" / "runs"
        run = root / RUN
        run.mkdir(parents=True)
        (run / "console_output.txt").write_bytes(
            b"error C1234\nAuthorization: Bearer private-marker\nC:\\Users\\example-owner\\example.gguf\n"
        )
        if marked:
            (run / "sync_model_provenance.txt").write_bytes(b"command=sync-model\r\n")
        if not package:
            return run
        (run / "ctest-42-123.txt").write_bytes(
            b"1/2 Test #1: one ......   Passed  0.01 sec\r\n2/2 Test #2: two ......***Skipped   0.01 sec\r\n100% tests passed, 0 tests failed out of 2\r\n"
        )
        subprocess.run(
            [
                "cmake",
                f"-DNANSHE_EVIDENCE_ROOT={root}",
                f"-DNANSHE_RUN_ID={RUN}",
                f"-DNANSHE_ARCHIVE_DIR={self.desktop}",
                f"-DNANSHE_SOURCE_ROOT={self.repo}",
                "-DNANSHE_OUTCOME=" + ("FAIL" if status else "PASS"),
                f"-DNANSHE_EXIT_CODE={status}",
                "-P",
                ROOT / WIN / "package_evidence.cmake",
            ],
            check=True,
            capture_output=True,
            timeout=30,
        )
        return run

    def test_both_help_paths(self):
        for entry in (Path("nanshe.bat"), WIN / "nanshe.bat"):
            rc, out = launch(self.repo, entry, ["help"], self.env)
            self.assertEqual(rc, 0, out)
            self.assertIn("nanshe.bat evidence [commit-SHA]", out)
            self.assertFalse(list(self.desktop.iterdir()))

    def test_default_short_full_repeat(self):
        paths = set()
        for args in ([], [self.head[:12].upper()], [self.head]):
            self.collect(*args)
            self.assertIn(self.head + " tree " + self.tree, self.console)
            self.assertIn("Remote freshness is unknown", self.console)
            self.assertIn("active not configured", self.console)
            self.assertIn(self.pin, self.log)
            self.assertIn("sync-model: NOT RUN", self.console)
            paths.add(self.path)
        self.assertEqual(len(paths), 3)
        self.assertTrue(all(p.is_file() for p in paths))

    def test_guard_no_mutating_commands_network_or_model(self):
        self.inject("guard")
        self.collect(self.head[:10], entry=WIN / "nanshe.bat")

    def test_dirty(self):
        (self.repo / "untracked").touch()
        self.assertIn("not clean", self.collect(code=2))

    def test_stale_tracking(self):
        git(self.repo, "update-ref", REF, self.parent)
        self.assertIn("stale", self.collect(code=2))
        self.assertIn("outside", self.collect(self.head, code=2))

    def test_missing_tracking(self):
        git(self.repo, "update-ref", "-d", REF)
        self.assertIn("origin/test unavailable", self.collect(code=2))

    def test_mismatch(self):
        self.assertIn("differs", self.collect(self.parent, code=2))

    def test_wrong_object_extra_arg_invalid_revision(self):
        for args in ([self.tree], [self.head, "extra"], ["HEAD"], ["0" * 40]):
            self.collect(*args, code=2)

    def test_peer_missing(self):
        self.env["VCCC_ROOT"] = str(self.home / "missing")
        self.assertIn("No peer was fetched", self.collect(code=2))

    def test_wrong_tree(self):
        pin = json.loads(self.pair.read_text())
        pin["tree"] = "0" * 40
        self.pair.write_text(json.dumps(pin))
        self.seal()
        self.assertIn("tree mismatch", self.collect(code=2))

    def test_existing_red_and_xml(self):
        p = self.saved()
        original = p.read_bytes()
        self.assertIn("sdp1.windows.vccc", self.collect())
        self.assertIn(b"> ctest", self.members["b02/original/gate.txt"])
        self.assertIn("b02/original/ctest.xml", self.members)
        self.assertEqual(p.read_bytes(), original)

    def test_current_red(self):
        self.saved(False)
        self.assertIn("saved B02 result", self.collect(code=1))

    def test_corrupt_history(self):
        p = self.saved()
        with p.open("ab") as f:
            f.write(b"damage")
        self.assertIn("checksum mismatch", self.collect(code=1))

    def test_sync_failure(self):
        self.history(8)
        self.assertIn("sync-model history: RED exit 8", self.collect(code=1))
        self.assertNotIn(b"example-owner", b"".join(self.members.values()))

    def test_sync_success_no_endpoint_credit(self):
        self.history()
        self.assertIn("sync-model history: reported PASS", self.collect())
        self.assertIn("Native compile / CTest: NOT RUN", self.console)

    def test_legacy(self):
        self.history(marked=False)
        self.assertIn("legacy build history", self.collect())
        self.assertNotIn("sync-model history", self.console)
        self.assertIn("1 passed, 1 skipped, 0 failed", self.console)

    def test_interrupted_saved_run(self):
        self.history(package=False)
        self.assertIn("INCOMPLETE", self.collect(code=2))
        self.assertIn("history/" + RUN + "/console_output.txt", self.members)

    def test_model_stat_only(self):
        p = self.home / "unread-marker.gguf"
        p.write_bytes(b"private-marker")
        self.env.update(
            NANSHE_MODEL=str(p),
            NANSHE_GRANITE_MODEL=str(self.home / "missing.gguf"),
            NANSHE_QWEN4_MODEL=r"\\unused\share\model.gguf",
        )
        self.assertIn("active present, granite missing, qwen4 unsafe", self.collect())
        self.assertNotIn("unread-marker", self.log)

    def test_exit8(self):
        self.inject("exit8")
        self.assertIn("stage=git-version exit=8", self.collect(code=1))
        self.assertIn("error C1234", self.console)
        self.assertIn("stdout retained", self.log)
        self.assertIn("[stderr", self.log)

    def test_timeout(self):
        self.inject("timeout")
        self.assertIn("exit=timeout", self.collect(code=1))
        self.assertIn("stdout retained", self.log)

    def test_interrupt(self):
        self.inject("interrupt")
        self.assertIn("exit=interrupted", self.collect(code=130))

    def test_directory_setup(self):
        self.env["NANSHE_ARCHIVE_DIR"] = str(self.repo)
        self.assertIn("stage=archive-directory", self.collect(code=2))
        self.assertIn(self.head, self.console)

    def test_custom_destination(self):
        self.env["NANSHE_ARCHIVE_DIR"] = str(self.home)
        self.collect()
        self.assertEqual(self.path.parent, self.home)

    def test_collisions(self):
        self.inject("collision")
        for suffix in ("0000000000.zip", "1000000000.zip.sha256"):
            (self.desktop / f"Nanshe-Collection-{self.head[:7]}-{suffix}").write_bytes(
                b"preserved"
            )
        self.collect()
        self.assertEqual(
            sum(p.read_bytes() == b"preserved" for p in self.desktop.iterdir()), 2
        )

    def test_storage_retry(self):
        for case in ("archive-create", "archive-verify", "sidecar-verify"):
            self.inject(case)
            self.assertIn("stage=" + case, self.collect(code=1))
            self.assertEqual(self.path.parent, self.home)

    def test_ambiguous_object(self):
        self.inject("ambiguous")
        self.assertIn("ambiguous", self.collect(self.head[:7], code=2))

    def test_postflight_source_change(self):
        self.inject("postflight")
        self.env["WRONG_HEAD"] = self.parent
        self.assertIn("Source changed", self.collect(code=2))

    def test_installed_dispatch(self):
        shutil.copyfile(self.repo / WIN / "nanshe.bat", self.home / "installed.bat")
        self.env["NANSHE_ROOT"] = str(self.repo)
        self.collect(entry=Path("../installed.bat"))

    def test_skip_private_replay(self):
        run = self.history(package=False)
        (run / "private.nshc").write_bytes(b"checkpoint-never-include")
        self.collect()
        self.assertEqual(set(self.members), {"gate.txt"})

    def test_explicit_missing_install_does_not_switch_checkout(self):
        shutil.copyfile(self.repo / WIN / "nanshe.bat", self.home / "installed.bat")
        self.env["NANSHE_ROOT"] = str(self.home / "missing")
        rc, out = launch(self.repo, Path("../installed.bat"), ["collect-evidence"], self.env)
        self.assertEqual(rc, 2, out)
        self.assertIn("BLOCKED stage=launcher", out)
        self.assertFalse(list(self.desktop.iterdir()))

    def test_missing_python_collector(self):
        other = self.home / "other checkout"
        (other / WIN).mkdir(parents=True)
        (other / WIN / "nanshe_evidence.py").write_text("raise SystemExit(42)")
        self.env["NANSHE_ROOT"] = str(other)
        (self.repo / WIN / "nanshe_evidence.py").unlink()
        rc, out = launch(self.repo, Path("nanshe.bat"), ["collect-evidence"], self.env)
        self.assertEqual(rc, 2, out)
        self.assertIn("BLOCKED stage=launcher", out)
        self.assertNotIn("Verified ZIP", out)

    def test_standalone_ctest(self):
        folder = self.desktop / "SalixNanshe"
        folder.mkdir()
        (folder / "nanshe-ctest-12-34.txt").write_text("token=private-marker")
        (folder / "nanshe-ctest-discovery-12-34.txt").write_text("Total Tests: 4")
        self.assertIn("Source unknown", self.collect())
        self.assertEqual(len(self.members), 3)

    def test_stable_only_legacy(self):
        self.history(marked=False)
        dest = self.home / "saved"
        dest.mkdir()
        for ext in ("zip", "zip.sha256"):
            shutil.copy(self.desktop / ("Nanshe_Evidence." + ext), dest)
        self.desktop.rename(self.home / "outside")
        self.env["NANSHE_ARCHIVE_DIR"] = str(dest)
        self.assertIn("legacy build history", self.collect())

    def test_storage_exhaustion(self):
        self.saved()
        self.inject("permanent")
        self.collect(code=1, recovery=True)
        self.assertIn("b02/original/ctest.xml", self.members)


if __name__ == "__main__":
    print(
        "Launcher execution:",
        "Windows cmd.exe"
        if os.name == "nt"
        else "limited portable batch trace, no Windows credit",
        flush=True,
    )
    unittest.main()
