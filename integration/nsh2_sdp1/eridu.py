"""Pinned x64 Developer Command Prompt acceptance. No GUI, weights or online research."""

import argparse
import hashlib
import os
import re
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
import zipfile
from pathlib import Path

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


def require(value, message):
    if not value:
        raise RuntimeError(message)


def run(*args, quiet=False, timeout=300):
    p = subprocess.run(
        args,
        check=False,
        capture_output=True,
        timeout=timeout,
        stdin=subprocess.DEVNULL,
    )
    if not quiet or p.returncode:
        print(">", subprocess.list2cmdline(list(map(str, args))))
        print((p.stdout + p.stderr).decode("utf-8", errors="replace"), flush=True)
    require(p.returncode == 0, f"command failed with exit {p.returncode}")
    return p.stdout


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


def stage(paths, repo, pin, destination):
    # Copy committed blobs only, never execute a VCCC build script or touch its worktree.
    git = ("git", "-C", repo)
    actual = (
        run(*git, "rev-parse", "--verify", pin + "^{commit}", quiet=True)
        .decode()
        .strip()
    )
    require(actual == pin, "wrong peer revision")
    run(*git, "log", "-1", "--format=VCCC %H %T", pin)
    for name in paths:
        raw = run(*git, "cat-file", "blob", pin + ":" + name, quiet=True)
        out = destination / name
        out.parent.mkdir(parents=True, exist_ok=True)
        with out.open("xb") as f:
            f.write(raw)
        print(hashlib.sha256(raw).hexdigest(), name)


def build(args, work):
    require(sys.platform == "win32" and sys.maxsize > 2**32, "use x64 Windows Python")
    gate = (
        sys.executable,
        "-B",
        ROOT / "scripts/windows/nanshe_source_pin.py",
        "check",
        ROOT,
        args.nanshe,
    )
    run(*gate)
    run("git", "-C", ROOT, "log", "-1", "--format=Nanshe %H %T")
    try:
        repo = args.vccc_root
        if (
            not (repo / ".git").exists()
            or subprocess.run(
                ["git", "-C", repo, "cat-file", "-e", args.vccc + "^{commit}"],
                capture_output=True,
                timeout=30,
                check=False,
            ).returncode
        ):
            require(
                args.fetch_vccc, "pinned peer absent, pass --vccc-root or --fetch-vccc"
            )
            repo = work / "mirror.git"
            run("git", "init", "--bare", repo)
            run(
                "git",
                "-C",
                repo,
                "fetch",
                "--no-tags",
                "--depth=1",
                "https://github.com/Ebdsaleh/VirtualCompanyCommandCentre.git",
                args.vccc,
                timeout=600,
            )
        run(sys.executable, "-B", HERE / "gate_tests.py", "-v")
        stage(PEER, repo, args.vccc, work / "peer")
        out = work / "build"
        run(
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
        run("cmake", "--build", out, "--parallel", "4", timeout=1200)
        for name in (
            "packet_vectors",
            "nanshe-packet",
            "packet_witness",
            "packet_pair",
        ):
            exe = out / (name + ".exe")
            print(hashlib.sha256(exe.read_bytes()).hexdigest(), exe.name)
        report = work / "ctest.xml"
        run(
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
        validate(report)
    finally:
        run(*gate)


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
    import contextlib
    import uuid

    archive = dest / f"Nanshe-B02-{args.nanshe[:7]}-{uuid.uuid4().hex[:10]}.zip"
    status = 1
    with tempfile.TemporaryDirectory(prefix="B02-") as folder:
        work = Path(folder)
        log = work / "gate.txt"
        print("Running the paired Windows gate. Evidence", archive, flush=True)
        with log.open("x", encoding="utf-8") as f, contextlib.redirect_stdout(f):
            print("Nanshe", args.nanshe, "VCCC", args.vccc)
            try:
                build(args, work)
                print(
                    "PASS paired Windows fixture 11/11. GUI, real model and external HTTPS untested."
                )
                status = 0
            except (
                RuntimeError,
                OSError,
                subprocess.SubprocessError,
                ET.ParseError,
                ValueError,
            ) as error:
                print("RED", error)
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
        print(log.read_text(encoding="utf-8").splitlines()[-1])
    return status


if __name__ == "__main__":
    sys.exit(main())
