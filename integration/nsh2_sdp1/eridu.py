"""Pinned x64 Developer Command Prompt acceptance. No GUI, weights or online research."""

import argparse
import contextlib
import hashlib
import os
import re
import sys
import tempfile
import uuid
import xml.etree.ElementTree as ET
import zipfile
from pathlib import Path

from gate_diagnostics import Gate, require

PASS = "PASS paired Windows fixture 11/11. GUI, real model and external HTTPS untested."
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


def validate(report):
    results = ET.parse(report).findall(".//testcase")
    require(
        len(results) == len(TESTS) and {t.get("name") for t in results} == TESTS,
        "test inventory differs from paired B02 gate",
    )
    for t in results:
        require(
            t.get("status") == "run"
            and not any(t.find(x) is not None for x in ("skipped", "error", "failure")),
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
    repo = args.vccc_root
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


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("nanshe")
    parser.add_argument("vccc")
    parser.add_argument(
        "--vccc-root", type=Path, default=ROOT.parent / "VirtualCompanyCommandCentre"
    )
    parser.add_argument(
        "--fetch-vccc",
        action="store_true",
        help="fetch pinned peer to temporary bare repo if missing",
    )
    args = parser.parse_args()
    if any(not re.fullmatch("[a-f0-9]{40}", s) for s in (args.nanshe, args.vccc)):
        parser.error("two full lowercase Git commit IDs required")
    os.environ["GIT_NO_REPLACE_OBJECTS"] = "1"
    os.environ["GIT_OPTIONAL_LOCKS"] = "0"
    os.environ["GIT_TERMINAL_PROMPT"] = "0"
    dest = Path.home() / "Desktop"
    if not dest.is_dir():
        dest = Path.home()
    return acceptance(args, dest)


def acceptance(args, dest):
    archive = dest / f"Nanshe-B02-{args.nanshe[:7]}-{uuid.uuid4().hex[:10]}.zip"
    gate = Gate(TESTS)
    with tempfile.TemporaryDirectory(prefix="B02-") as folder:
        work = Path(folder)
        log = work / "gate.txt"
        print("Running the paired Windows gate. Evidence", archive, flush=True)
        stream = log.open("x", encoding="utf-8", errors="backslashreplace")
        with stream as f, contextlib.redirect_stdout(f):
            print("Nanshe", args.nanshe, "VCCC", args.vccc)
            with gate.capture():
                build(args, work, gate)
            if not gate.failures:
                print(PASS)
        # The VCCC reader requires exactly gate.txt and (when produced) ctest.xml.
        with zipfile.ZipFile(archive, "x", zipfile.ZIP_DEFLATED) as z:
            for path in (log, work / "ctest.xml"):
                if path.is_file():
                    z.write(path, path.name)
        with zipfile.ZipFile(archive) as z:
            require(z.testzip() is None, "evidence ZIP integrity failure")
        with Path(str(archive) + ".sha256").open(
            "x", encoding="ascii", newline="\n"
        ) as f:
            print(
                hashlib.sha256(archive.read_bytes()).hexdigest(),
                archive.name,
                sep="  ",
                file=f,
            )
        print("\n".join(gate.failures) if gate.failures else PASS, flush=True)
    return int(bool(gate.failures))


if __name__ == "__main__":
    sys.exit(main())
