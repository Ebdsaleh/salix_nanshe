"""Collect offline Nanshe evidence. No build, acceptance, model load or remote update."""

import contextlib
import io
import json
import os
import platform
import re
import shutil
import signal
import sys
import tempfile
from datetime import datetime, timezone
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path[:0] = [str(HERE), str(ROOT / "integration/nsh2_sdp1")]

from gate_diagnostics import Gate, require
from gate_evidence import retain_bundle
from nanshe_evidence_inputs import flat_tests, local, models, saved_b02, saved_sync

HEX = r"[0-9a-f]{40}"
TRACKING = "refs/remotes/origin/test"
FRESHNESS = "origin/test is the last locally fetched value. Remote freshness is unknown. No fetch was performed."


class Blocked(Exception):
    """An input or prerequisite is unavailable."""


def check(condition, message):
    if not condition:
        raise Blocked(message)


class Report:
    def __init__(self):
        self.gate = Gate(set())
        self.gate.locations[ROOT] = "<Nanshe checkout>"
        self.head = ""
        self.peer_pin = ""
        self.files = {}
        self.log = io.StringIO()
        self.rows = {
            "Source": "NOT RUN",
            "VCCC peer": "NOT RUN",
            "Model files": "NOT RUN",
            "sync-model": "NOT RUN",
            "Native compile / CTest": "NOT RUN",
            "B02 endpoint / VCCC pairing": "NOT RUN",
            "B02 original": "NATIVE_RED exit 8 at 2ad21f9 (original archive not found)",
            "Readiness": "HELD (0x30 experimental)",
        }
        self.issues = []

    def problem(self, status, stage, message):
        child = (
            f" exit={self.gate.exit}"
            if isinstance(self.gate.exit, int) and self.gate.exit
            else ""
        )
        self.issues.append(f"{status} stage={stage}{child} - {message}")
        print(self.issues[-1])

    @contextlib.contextmanager
    def stage(self, name):
        self.gate.begin(name)
        with self.gate.capture():
            try:
                yield
            except Blocked as exc:
                self.problem("BLOCKED", self.gate.stage, str(exc))

    def result(self):
        if self.gate.failures or any(x.startswith("RED ") for x in self.issues):
            return "RED"
        return "BLOCKED" if self.issues else "PASS"

    def contents(self):
        summary = "\n".join(f"{key}: {value}" for key, value in self.rows.items())
        return {
            "gate.txt": (
                self.log.getvalue()
                + "\n"
                + summary
                + "\nCollection "
                + self.result()
                + "\n"
            ).encode(),
            **self.files,
        }

    def show(self, pair, recovery):
        print("\n========== NANSHE EVIDENCE", self.result(), "==========")
        print(FRESHNESS)
        for key, value in self.rows.items():
            print(f"{key}: {value}")
        for line in self.issues + self.gate.failures:
            print(line)
        if "Native scope" not in self.rows:
            print("This result covers evidence collection only. No endpoint or model was started.")
        if self.result() != "PASS":
            print(
                "No retry or checkout change needed. The developer will review the evidence."
            )
        if pair:
            archive, side, digest = pair
            print("Verified ZIP:", archive)
            print("Verified SHA-256 file:", side)
            print("SHA-256:", digest)
            print("Attach only the ZIP in this chat. Choose + > Add files.")
            print("Paste this path into File name and choose Open:")
            print(archive)
            print("File Explorer folder:", archive.parent)
            print("No extraction or extra command. Nothing was uploaded.")
        else:
            print("RED: No verified ZIP and checksum pair.")
            print("Local diagnostics:", recovery or "No writable recovery storage.")
        if any("exit=interrupted" in s for s in self.gate.failures):
            return 130
        return {"PASS": 0, "RED": 1, "BLOCKED": 2}[self.result()]

    def git(self, repo, stage, *args, probe=False):
        print(stage, "git", *args)
        out = self.gate.run(
            stage,
            "git",
            "-c",
            "core.fsmonitor=false",
            "-C",
            repo,
            *args,
            timeout=20,
            quiet=True,
            probe=probe,
        )
        return out.decode("ascii").strip() if out is not None else ""

    def identity(self, repo, ref, stage):
        out = self.git(
            repo, stage, "rev-parse", "--verify", ref + "^{commit}", probe=True
        )
        check(re.fullmatch(HEX, out), stage + " unavailable in local Git history.")
        tree = self.git(repo, stage, "rev-parse", "--verify", out + "^{tree}")
        check(re.fullmatch(HEX, tree), "Missing local tree.")
        return out, tree

    def source(self, revision):
        check(
            local(ROOT / ".git") and (ROOT / ".git").exists(),
            "The launcher is not in a local Nanshe checkout.",
        )
        self.head, tree = self.identity(ROOT, "HEAD", "HEAD")
        self.rows["HEAD"] = f"{self.head} tree {tree}"
        self.rows["Source"] = "BLOCKED"
        tip, tip_tree = self.identity(ROOT, TRACKING, "origin/test")
        self.rows["origin/test"] = f"{tip} tree {tip_tree}"
        selected = tip
        if revision:
            self.gate.begin("revision")
            check(
                re.fullmatch("[a-fA-F0-9]{4,40}", revision),
                "Expected one unique hexadecimal commit SHA (4 to 40 characters).",
            )
            matches = self.git(
                ROOT, "revision", "rev-parse", "--disambiguate=" + revision.lower()
            ).splitlines()
            check(
                len(matches) == 1 and re.fullmatch(HEX, matches[0]),
                "Commit ID is unknown or ambiguous locally.",
            )
            selected = matches[0]
            check(
                self.git(ROOT, "revision", "cat-file", "-t", selected) == "commit",
                "The ID must identify a commit, not another Git object.",
            )
            self.git(
                ROOT, "branch", "merge-base", "--is-ancestor", selected, tip, probe=True
            )
            check(
                self.gate.exit == 0,
                "Requested commit is outside the locally fetched test history.",
            )
        self.rows["Selected"] = selected
        self.gate.begin("source-match")
        check(
            selected == self.head,
            "Checked-out HEAD differs from the selected commit. The tracking ref may be stale. No source was changed.",
        )
        self.clean()
        self.rows["Source"] = "PASS - exact clean checkout"
        return tip

    def clean(self):
        changed = self.gate.run(
            "cleanliness",
            "git",
            "-c",
            "core.fsmonitor=false",
            "-C",
            ROOT,
            "status",
            "--porcelain=v1",
            "--untracked-files=all",
            "--ignore-submodules=none",
            timeout=30,
            quiet=True,
        )
        check(not changed, "Working tree is not clean. Local changes were preserved.")

    def peer(self):
        raw = self.git(
            ROOT,
            "pairing-manifest",
            "cat-file",
            "blob",
            self.head + ":scripts/windows/b02_pairing.json",
        )
        pin = json.loads(raw)
        require(
            pin.get("protocol") == "NSH2 Profile 1 + SDP1"
            and pin.get("shipping") is False
            and pin.get("capability") == "0x30"
            and pin.get("repository") == "Ebdsaleh/VirtualCompanyCommandCentre"
            and re.fullmatch(HEX, pin.get("commit", ""))
            and re.fullmatch(HEX, pin.get("tree", "")),
            "invalid immutable B02 pairing manifest",
        )
        self.peer_pin = pin["commit"]
        self.rows["VCCC peer"] = "BLOCKED - pinned " + pin["commit"]
        print(
            "Pinned VCCC:",
            pin["commit"],
            pin["tree"],
            pin["protocol"],
            pin["capability"],
        )
        repo = Path(
            os.environ.get("VCCC_ROOT", ROOT.parent / "VirtualCompanyCommandCentre")
        )
        self.gate.begin("peer-identity")
        check(
            local(repo) and local(repo / ".git") and (repo / ".git").exists(),
            "Local VCCC checkout unavailable. No peer was fetched.",
        )
        self.gate.locations[repo] = "<VCCC checkout>"
        actual = self.identity(repo, pin["commit"], "peer-identity")
        check(actual == (pin["commit"], pin["tree"]), "Pinned VCCC tree mismatch.")
        self.rows["VCCC peer"] = (
            f"PASS - local pinned object {actual[0]} tree {actual[1]}"
        )

    def collect(self, dest, home):
        print(
            "Nanshe offline diagnostic collection",
            datetime.now(timezone.utc).isoformat(),
        )
        print(FRESHNESS)
        print(
            "Host",
            platform.system(),
            platform.release(),
            platform.machine(),
            "Python",
            platform.python_version(),
        )
        print(
            "Command: nanshe.bat collect-evidence",
            "[explicit revision]" if os.getenv("NANSHE_EVIDENCE_REV") else "",
        )
        tip = None
        with self.stage("source"):
            tip = self.source(os.getenv("NANSHE_EVIDENCE_REV", ""))
        if tip:
            with self.stage("peer"):
                self.peer()
        with self.stage("toolchain"):
            for tool in ("git", "cmake", "ctest", "ninja"):
                if shutil.which(tool):
                    self.gate.run(tool + "-version", tool, "--version", timeout=10)
                else:
                    print(tool, "not available")
            cl = "detected" if shutil.which("cl") else "not detected"
            print("MSVC cl:", cl)
            target = os.getenv("VSCMD_ARG_TGT_ARCH", "").lower()
            self.rows["Toolchain"] = (
                "MSVC cl "
                + cl
                + ", target "
                + (target if target in ("x86", "x64", "arm", "arm64") else "unknown")
            )
            print(
                "Developer Prompt target",
                target if target in ("x86", "x64", "arm", "arm64") else "unknown",
            )
            for key in ("VisualStudioVersion", "VCToolsVersion", "WindowsSDKVersion"):
                value = os.getenv(key, "").rstrip("\\/")
                if re.fullmatch(r"[0-9.]+", value):
                    print(key, value)
        with self.stage("model-inventory"):
            self.rows["Model files"] = models()
        desktop = home / "Desktop"
        folders = [dest, desktop, home]
        logdir = Path(os.environ.get("NANSHE_LOG_DIR", desktop / "SalixNanshe"))
        with self.stage("saved-b02"):
            saved_b02(self, folders)
        with self.stage("saved-build"):
            saved_sync(self, folders, logdir)
        with self.stage("standalone-ctest"):
            flat_tests(self, logdir)
        if tip:
            with self.stage("source-postflight"):
                self.rows["Source"] = "BLOCKED - source postflight incomplete"
                check(
                    self.identity(ROOT, "HEAD", "postflight-HEAD")[0] == self.head
                    and self.identity(ROOT, TRACKING, "postflight-origin/test")[0]
                    == tip,
                    "Source changed during collection.",
                )
                self.clean()
                self.rows["Source"] = "PASS - exact clean checkout before and after"


def environment():
    # Read only local Git objects. In particular, disallow promisor lazy fetch.
    for key in list(os.environ):
        if key.upper() in {
            "GIT_DIR",
            "GIT_WORK_TREE",
            "GIT_INDEX_FILE",
            "GIT_OBJECT_DIRECTORY",
            "GIT_ALTERNATE_OBJECT_DIRECTORIES",
            "GIT_COMMON_DIR",
            "GIT_NAMESPACE",
            "GIT_SHALLOW_FILE",
            "GIT_EXEC_PATH",
            "GIT_CEILING_DIRECTORIES",
        } or key.upper().startswith(("GIT_CONFIG", "GIT_TRACE")):
            del os.environ[key]
    if hasattr(signal, "SIGBREAK"):
        signal.signal(signal.SIGBREAK, signal.default_int_handler)
    os.environ.update(
        GIT_OPTIONAL_LOCKS="0",
        GIT_NO_REPLACE_OBJECTS="1",
        GIT_TERMINAL_PROMPT="0",
        GIT_NO_LAZY_FETCH="1",
        GIT_ALLOW_PROTOCOL="",
        NoDefaultCurrentDirectoryInExePath="1",
    )


def main():
    environment()
    record = Report()
    dest = None
    with contextlib.redirect_stdout(record.log):
        with record.stage("archive-directory"):
            home = Path.home()
            desktop = home / "Desktop"
            preferred = Path(
                os.getenv(
                    "NANSHE_ARCHIVE_DIR",
                    desktop if local(desktop) and desktop.is_dir() else home,
                )
            )
            check(
                local(preferred)
                and preferred.is_dir()
                and not preferred.is_relative_to(ROOT),
                "Archive directory must be an existing local directory outside the checkout.",
            )
            dest = preferred
        with record.stage("collection"):
            if dest is None:
                dest = Path(tempfile.mkdtemp(prefix="Nanshe-collection-"))
            record.collect(dest, Path.home())
        pair, recovery = retain_bundle(
            dest,
            record.head[:7] or "unresolved",
            record.gate,
            record.contents,
            family="Nanshe-Collection",
        )
    return record.show(pair, recovery)


if __name__ == "__main__":
    sys.exit(main())
