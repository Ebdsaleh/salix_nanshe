"""Pinned x64 Developer Command Prompt acceptance. No GUI, weights or online research."""

import argparse
import contextlib
import hashlib
import io
import os
import platform
import re
import signal
import sys
import tempfile
import xml.etree.ElementTree as ET
from datetime import datetime, timezone
from pathlib import Path

from gate_diagnostics import Gate, Refusal, require
from gate_evidence import PASS, retain, summary
from gate_privacy import clean_report

__all__ = ["PASS", "acceptance", "main", "validate"]

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
PEER = (
    "include/vccc/core.hpp",
    "include/vccc/tracked_changes.hpp",
    "include/vccc/patch_preview.hpp",
    "include/vccc/linux_platform_folder.hpp",
    "include/vccc/research_consignment/datapacket.hpp",
    "include/vccc/research_consignment/sha256.hpp",
    "src/research_consignment/datapacket.cpp",
    "src/research_consignment/sha256.cpp",
    "src/windows_nsh2.hpp",
    "src/windows_nsh2.cpp",
    "src/windows_nsh2_transport.hpp",
    "src/windows_nsh2_transport.cpp",
)
TESTS = {"sdp1.vectors", "sdp1.golden"} | {
    "sdp1.windows." + name
    for name in [
        "peer",
        "store",
        "restart",
        "stop",
        "negative",
        "loss",
        "crash",
        "research",
        "vccc",
    ]
}


def complete(case):
    return case.get("status") == "run" and not any(
        case.find(x) is not None for x in ("skipped", "error", "failure")
    )


def validate(report):
    data = report.read_bytes() if isinstance(report, Path) else report.getvalue()
    require(
        not re.search(rb"<!DOCTYPE|<!ENTITY|\x00", data, re.IGNORECASE),
        "unsupported JUnit declaration",
    )
    results = ET.fromstring(data).findall(".//testcase")
    require(
        len(results) == len(TESTS) and {t.get("name") for t in results} == TESTS,
        "test inventory differs from paired B02 gate",
    )
    for t in results:
        require(
            complete(t),
            "incomplete or failed " + t.get("name"),
        )


def stage(gate, paths, repo, pin, destination):
    # Copy committed blobs only, never execute a VCCC build script or touch its worktree.
    git = ("git", "-C", repo)
    actual = (
        gate.run(
            "peer-pin", *git, "rev-parse", "--verify", pin + "^{commit}", quiet=True
        )
        .decode()
        .strip()
    )
    gate.begin("verify-peer-pin")
    require(actual == pin, "wrong peer revision")
    gate.run("peer-tree", *git, "log", "-1", "--format=VCCC %H %T", pin)
    for name in paths:
        raw = gate.run(
            "peer-blob " + name, *git, "cat-file", "blob", pin + ":" + name, quiet=True
        )
        gate.begin("stage " + name)
        out = destination / name
        out.parent.mkdir(parents=True, exist_ok=True)
        with out.open("xb") as f:
            f.write(raw)
        print(hashlib.sha256(raw).hexdigest(), name)


def build(args, work, gate):
    gate.locations.update(
        {
            ROOT: "<nanshe>",
            HERE: "<nanshe>/integration/nsh2_sdp1",
            ROOT
            / "scripts/windows/nanshe_source_pin.py": "<nanshe>/scripts/windows/nanshe_source_pin.py",
            HERE / "gate_tests.py": "<nanshe>/integration/nsh2_sdp1/gate_tests.py",
            work / "build": "<work>/build",
            work / "ctest.xml": "<work>/ctest.xml",
            work / "mirror.git": "<work>/mirror.git",
            "-DVCCC_CLIENT_ROOT="
            + str(work / "peer"): "-DVCCC_CLIENT_ROOT=<work>/peer",
        }
    )
    gate.begin("platform")
    require(sys.platform == "win32" and sys.maxsize > 2**32, "use x64 Windows Python")
    pin = (
        sys.executable,
        "-B",
        ROOT / "scripts/windows/nanshe_source_pin.py",
        "check",
        ROOT,
        args.nanshe,
    )
    gate.run("source-preflight", *pin)
    with gate.capture():
        paired(args, work, gate)
    gate.run("source-postflight", *pin)


def paired(args, work, gate):
    gate.run("source-tree", "git", "-C", ROOT, "log", "-1", "--format=Nanshe %H %T")
    for tool in ("git", "cmake", "ctest", "ninja"):
        gate.run(tool + "-version", tool, "--version", timeout=30)
    repo = args.vccc_root or ROOT.parent / "VirtualCompanyCommandCentre"
    gate.locations[repo] = "<VCCC checkout>"
    gate.begin("peer-discovery")
    if (
        not (repo / ".git").exists()
        or gate.run(
            "peer-discovery",
            "git",
            "-C",
            repo,
            "cat-file",
            "-e",
            args.vccc + "^{commit}",
            quiet=True,
            timeout=30,
            probe=True,
        )
        is None
    ):
        require(args.fetch_vccc, "pinned peer absent, pass --vccc-root or --fetch-vccc")
        repo = work / "mirror.git"
        gate.run("peer-init", "git", "init", "--bare", repo)
        gate.run(
            "peer-fetch",
            "git",
            "-C",
            repo,
            "fetch",
            "--no-tags",
            "--depth=1",
            "https://github.com/Ebdsaleh/VirtualCompanyCommandCentre.git",
            args.vccc,
            timeout=600,
            quiet=True,
        )
    gate.run("parser-self-tests", sys.executable, "-B", HERE / "gate_tests.py", "-v")
    stage(gate, PEER, repo, args.vccc, work / "peer")
    out = work / "build"
    gate.run(
        "configure",
        "cmake",
        "-S",
        HERE,
        "-B",
        out,
        "-G",
        "Ninja",
        "-DCMAKE_BUILD_TYPE=Release",
        "-DCMAKE_C_COMPILER=cl",
        "-DCMAKE_CXX_COMPILER=cl",
        "-DB02_ERIDU=ON",
        "-DNANSHE_ENABLE_NET=ON",
        "-DNANSHE_ENABLE_LLAMA=OFF",
        "-DVCCC_CLIENT_ROOT=" + str(work / "peer"),
    )
    gate.run("build", "cmake", "--build", out, "--parallel", "4", timeout=1200)
    for name in (
        "packet_vectors",
        "nanshe-packet",
        "packet_witness",
        "packet_pair",
    ):
        gate.begin("hash " + name + ".exe")
        exe = out / (name + ".exe")
        print(hashlib.sha256(exe.read_bytes()).hexdigest(), exe.name)
    report = work / "ctest.xml"
    gate.run(
        "paired-tests",
        "ctest",
        "--test-dir",
        out,
        "--no-tests=error",
        "--output-on-failure",
        "-V",
        "--output-junit",
        report,
        timeout=1200,
    )
    gate.begin("junit-inventory")
    validate(report)


class Arguments(argparse.ArgumentParser):
    def error(self, message):
        # Never include malformed user arguments in the log or console.
        raise Refusal("expected two full lowercase commit IDs and supported options")


def main():
    parser = Arguments(description=__doc__, allow_abbrev=False)
    parser.add_argument("nanshe")
    parser.add_argument("vccc")
    parser.add_argument("--vccc-root", type=Path, default=None)
    parser.add_argument(
        "--fetch-vccc",
        action="store_true",
        help="fetch pinned peer to temporary bare repo if missing",
    )
    try:
        args = parser.parse_args()
    except Refusal:
        args = argparse.Namespace(nanshe="", vccc="")
    if hasattr(signal, "SIGBREAK"):
        signal.signal(signal.SIGBREAK, signal.default_int_handler)
    return acceptance(args)


def pin_label(pin):
    return pin if re.fullmatch("[a-f0-9]{40}", pin) else "INVALID"


def provenance(args):
    print("UTC", datetime.now(timezone.utc).isoformat())
    print(
        "Host",
        platform.system(),
        platform.release(),
        platform.machine(),
        "Python",
        platform.python_version(),
        "64-bit" if sys.maxsize > 2**32 else "32-bit",
    )
    for key in ("VisualStudioVersion", "VCToolsVersion", "WindowsSDKVersion"):
        version = os.environ.get(key, "").rstrip("\\/")
        if re.fullmatch(r"[0-9.]{1,40}", version):
            print(key, version)
    print("Driver SHA-256", hashlib.sha256(Path(__file__).read_bytes()).hexdigest())
    print(
        "Entry: python -B integration/nsh2_sdp1/eridu.py",
        pin_label(args.nanshe),
        pin_label(args.vccc),
        "--vccc-root <VCCC checkout>" if getattr(args, "vccc_root", None) else "",
        "--fetch-vccc" if getattr(args, "fetch_vccc", False) else "",
    )
    print(
        "Peer location:", "explicit" if getattr(args, "vccc_root", None) else "default"
    )
    print("Full tool streams below. Credentials and Git source payloads excluded.")


def capture_report(xml, gate):
    if not xml.is_file():
        require(gate.failures, "missing CTest report")
        return None
    report = clean_report(xml.read_bytes())
    try:
        cases = ET.fromstring(report).findall(".//testcase")
    except ET.ParseError:
        print("Incomplete XML retained for diagnosis")
    else:
        passed = {case.get("name") for case in cases if complete(case)}
        gate.failed_cases = sorted(TESTS - passed)
        if gate.failed_cases:
            print("Failed or incomplete CTests:", ", ".join(gate.failed_cases))
    return report


def acceptance(args, dest=None):
    gate = Gate(TESTS)
    transcript = io.StringIO()
    source, peer = pin_label(args.nanshe), pin_label(args.vccc)
    report = None
    print(
        "Nanshe B02 running. The final summary will show the attachment path.",
        flush=True,
    )
    with contextlib.redirect_stdout(transcript):
        print("Nanshe", source, "VCCC", peer)
        with gate.capture():
            gate.begin("evidence-directory", "select local evidence directory")
            if dest is None:
                home = Path.home()
                dest = home / "Desktop" if (home / "Desktop").is_dir() else home
            gate.begin("setup")
            provenance(args)
            gate.begin("arguments", "python -B eridu.py <Nanshe commit> <VCCC commit>")
            require(
                "INVALID" not in (source, peer),
                "expected two full lowercase commit IDs and supported options",
            )
            os.environ["GIT_NO_REPLACE_OBJECTS"] = "1"
            os.environ["GIT_OPTIONAL_LOCKS"] = "0"
            os.environ["GIT_TERMINAL_PROMPT"] = "0"
            gate.begin("workspace", "create isolated build directory")
            with tempfile.TemporaryDirectory(prefix="B02-") as folder:
                work = Path(folder)
                with gate.capture():
                    build(args, work, gate)
                with gate.capture():
                    gate.begin("junit-capture", "retain sanitized CTest report")
                    report = capture_report(work / "ctest.xml", gate)
                    if not gate.failures:
                        validate(io.BytesIO(report))
                gate.begin("workspace-cleanup", "close isolated build directory")
        pair, recovery = retain(dest, source[:7], transcript, report, gate)
    summary(pair, recovery, gate)
    if any("exit=interrupted" in failure for failure in gate.failures):
        return 130
    if "INVALID" in (source, peer):
        return 2
    return int(bool(gate.failures))


if __name__ == "__main__":
    sys.exit(main())
