"""Windows x64 evidence. Only explicit backend and resident profiles uses local model settings."""

import contextlib
import hashlib
import json
import os
import platform
import re
import shutil
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
from datetime import datetime, timezone
from pathlib import Path

sys.path[:0] = [
    str(Path(__file__).resolve().parent),
    str(Path(__file__).resolve().parents[2] / "integration/nsh2_sdp1"),
]
from gate_diagnostics import Gate, Refusal, require
from gate_evidence import retain_bundle, sha
from gate_privacy import clean_report, sanitize
from qualify_b03 import Missing, desktop

from nanshe_evidence import ROOT, Blocked, Report, check, environment
from nanshe_evidence_inputs import local

CASES = {"sdp1." + s for s in ("vectors", "golden", "pool", "compiler", "research.pages")}
CASES.update(
    "sdp1.windows." + s
    for s in ["resident", "startup", "peer", "store", "restart", "stop", "negative", "loss", "crash", "research"]
)
TARGETS = ("nanshe-packet", "packet_vectors", "packet_pool", "packet_pages", "packet_witness", "packet_resident")
CONFIG = {
    "CMAKE_BUILD_TYPE": "Debug",
    "NANSHE_ENABLE_LLAMA": "ON",
    "NANSHE_CUDA_BUILD": "OFF",
    "GGML_CUDA": "OFF",
    "GGML_NATIVE": "OFF",
    "NANSHE_ENABLE_NET": "ON",
    "NANSHE_ENABLE_PDFIUM": "OFF",
    "B02_ERIDU": "ON",
    "CMAKE_EXPORT_COMPILE_COMMANDS": "ON",
    "FETCHCONTENT_FULLY_DISCONNECTED": "ON",
}
COMPILER = re.compile(
    r"\b([a-zA-Z0-9_]+[.](?:h|cpp|hpp|c))\((\d{1,7})\): (?:fatal error|error|warning) ((?:C|LNK|MSB|D)\d{4})\b"
)


class NativeGate(Gate):
    def __init__(self):
        super().__init__(CASES)
        self.commands = []

    def run(self, stage, *argv, **kwargs):
        command = sanitize(subprocess.list2cmdline([str(v) for v in argv]))
        if stage.startswith(("C0-", "C1-", "C2-", "resident-pair")):
            command = "isolated local model smoke " + stage
        try:
            return super().run(stage, *argv, **kwargs)
        finally:
            self.command = command
            self.commands.append(
                {
                    "stage": stage,
                    "command": command,
                    "exit": self.exit,
                    "timeout_s": kwargs.get("timeout", 300),
                }
            )

    def output(self, stream, raw):
        if os.getenv("NANSHE_EVIDENCE_PROFILE") == "backend" and len(raw) > 512 * 1024:
            print("Bounded transcript, original bytes", len(raw), hashlib.sha256(raw).hexdigest())
            raw = raw[-512 * 1024:]
        super().output(stream, raw)
        for file, line, code in COMPILER.findall(raw.decode("utf-8", "replace"))[:8]:
            self.tail.append(
                f"{file}({line}) {code}" + (" constant conditional" if code == "C4127" else "")
            )
        self.tail = self.tail[-14:]


def digest(path):
    h = hashlib.sha256()
    with path.open("rb") as f:
        for block in iter(lambda: f.read(1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()


def toolchain(g, meta):
    g.begin("toolchain", "resolve VS 2022 x64, CMake, CTest and Ninja")
    check(
        sys.platform == "win32" and sys.maxsize > 2**32,
        "Requires Windows x64 Developer Command Prompt and 64-bit Python.",
    )
    check(os.getenv("VSCMD_ARG_TGT_ARCH", "x64").lower() == "x64", "Expected x64 target.")
    for tool in ("cl.exe", "link.exe", "rc.exe", "cmake", "ctest", "ninja", "git"):
        path = shutil.which(tool)
        check(
            path and local(Path(path)),
            tool + " missing or non-local. Use VS 2022 x64 Developer Command Prompt.",
        )
        meta["tools"][tool] = {"path": sanitize(path), "sha256": digest(Path(path))}
    for tool in ("cmake", "ctest", "ninja", "git"):
        g.run("version-" + tool, tool, "--version", timeout=15)


def inspect_config(build, record):
    cache = {}
    for line in (build / "CMakeCache.txt").read_text(encoding="utf-8").splitlines():
        if m := re.match(r"^(\w+):\w+=(.*)$", line):
            cache[m[1]] = m[2]
    expected = {**CONFIG, "CMAKE_GENERATOR": "Ninja"}
    observed = {k: cache.get(k) for k in expected}
    record.meta["observed_configuration"] = observed
    require(observed == expected, "configured build differs from the requested CPU policy")
    entries = json.loads((build / "compile_commands.json").read_bytes())
    bridge = [v for v in entries if Path(v["file"]).name == "Llama_Engine.cpp"]
    require(len(bridge) == 1, "missing or ambiguous bridge compile command")
    line = bridge[0]["command"]
    record.files["compiler.txt"] = (sanitize(line) + "\n").encode()
    require(
        bool(re.search(r'(?i)(?:^|[\\/ "])cl(?:\.exe)?(?=[" ]|$)', line))
        and all(s in line.split() for s in ("/W4", "/WX"))
        and "NANSHE_WITH_CUDA=0" in line
        and not re.search(r"(?i)[/-](?:WX-|wd4127)", line),
        "expected MSVC CPU compile with /W4 /WX",
    )


def verify_pe(p):
    require(p.is_file() and local(p), "missing or unsafe expected executable")
    with p.open("rb") as f:
        header = f.read(64)
        require(len(header) == 64 and header[:2] == b"MZ", "invalid executable")
        offset = int.from_bytes(header[60:64], "little")
        require(64 <= offset < 1 << 20, "invalid PE offset")
        f.seek(offset)
        require(f.read(6) == b"PE\0\0\x64\x86", "target is not x64 PE")


def inventory(build, record):
    for target in TARGETS:
        p = build / (target + (".dll" if target == "packet_resident" else ".exe"))
        verify_pe(p)
        record.meta["artifacts"][p.name] = {"bytes": p.stat().st_size, "sha256": digest(p)}


def expected_commands(build, src, compiler):
    python = Path(sys.executable)
    endpoint = build / "nanshe-packet.exe"
    witness = build / "packet_witness.exe"
    commands = {
        "sdp1.vectors": [build / "packet_vectors.exe"],
        "sdp1.pool": [build / "packet_pool.exe"],
        "sdp1.research.pages": [build / "packet_pages.exe"],
        "sdp1.golden": [python, "-B", src / "golden.py", "--check"],
        "sdp1.compiler": [python, "-I", "-B", src / "compiler_guard.py", compiler],
        "sdp1.windows.resident": [python, "-B", src / "resident_demo.py", endpoint],
        "sdp1.windows.startup": [python, "-B", src / "startup_assets.py", witness, endpoint],
    }
    for group in ("peer", "store", "restart", "stop", "negative", "loss", "crash", "research"):
        commands["sdp1.windows." + group] = [witness, endpoint, group]
    return commands


def validate_discovery(data, build, src, compiler, meta):
    # Validate the actual CTest argv, never execute anything from this document.
    def unique(pairs):
        result = dict(pairs)
        require(len(result) == len(pairs), "duplicate CTest JSON field")
        return result

    try:
        doc = json.loads(data, object_pairs_hook=unique)
    except (ValueError, RecursionError) as exc:
        raise Refusal("invalid CTest JSON") from exc
    require(isinstance(doc, dict) and doc.get("kind") == "ctestInfo"
            and isinstance(doc.get("version"), dict)
            and type(doc["version"].get("major")) is int and doc["version"]["major"] == 1
            and isinstance(doc.get("tests"), list), "expected CTest JSON-v1")
    tests = doc["tests"]
    require(all(isinstance(t, dict) and isinstance(t.get("name"), str) for t in tests),
            "invalid CTest record")
    names = [t["name"] for t in tests]
    meta["discovery"] = names
    missing = sorted(CASES - set(names))
    require(len(names) == len(CASES) and set(names) == CASES,
            f"expected {len(CASES)} unique native tests, found {len(names)}, missing {missing}")
    expected = expected_commands(build, src, compiler)
    require(expected.keys() == CASES, "inconsistent native command inventory")
    checked = meta["verified_commands"] = []
    for test in tests:
        name = test["name"]
        argv = test.get("command")
        require(isinstance(argv, list) and argv and all(isinstance(x, str) and x.strip() for x in argv),
                name + " missing or invalid executable command")
        props = test.get("properties", [])
        require(test.get("config") == "Debug" and isinstance(props, list)
                and all(isinstance(p, dict) and p.get("name") != "DISABLED" for p in props),
                name + " disabled or invalid Debug configuration")
        require(len(argv) == len(expected[name]), name + " unexpected argument count")
        for arg, want in zip(argv, expected[name]):
            if isinstance(want, Path):
                require(Path(arg) == want and want.is_file(), name + " unexpected or absent file " + want.name)
            else:
                require(arg == want, name + " unexpected command argument")
        checked.append(name)


def validate_xml(data):
    root = ET.fromstring(data)
    cases = root.findall("testcase")
    require(
        root.tag == "testsuite"
        and root.get("tests") == str(len(CASES))
        and all(root.get(k) == "0" for k in ("failures", "disabled", "skipped"))
        and root.get("errors", "0") == "0"
        and len(cases) == len(CASES)
        and {c.get("name") for c in cases} == CASES
        and all(
            c.get("status") == "run"
            and not any(c.find(k) is not None for k in ("error", "failure", "skipped"))
            for c in cases
        ),
        "CTest inventory, result count or case status mismatch",
    )


def campaign(r, work):
    g = r.gate
    toolchain(g, r.meta)
    src = ROOT / "integration/nsh2_sdp1"
    build = work / "build"
    g.begin("compiler-probe")
    probe = work / "target.cpp"
    probe.write_text(
        "#if !defined(_M_X64) || !defined(_MSC_VER) || defined(__clang__) || defined(_M_ARM64EC)\n#error MSVC x64 required\n#endif\nstatic_assert(sizeof(void*)==8);\n",
        encoding="ascii",
    )
    g.run(
        "compiler-probe",
        "cl.exe",
        "/nologo",
        "/W4",
        "/WX",
        "/std:c++17",
        "/Bv",
        "/Zs",
        probe,
        timeout=30,
    )
    g.run(
        "configure",
        "cmake",
        "-S",
        src,
        "-B",
        build,
        "-G",
        "Ninja",
        "-DCMAKE_C_COMPILER=cl",
        "-DCMAKE_CXX_COMPILER=cl",
        "-DPython3_EXECUTABLE=" + sys.executable,
        *["-D" + k + "=" + v for k, v in CONFIG.items()],
        timeout=150,
    )
    g.begin("configuration-check", "inspect CMakeCache and CPU compile command")
    inspect_config(build, r)
    r.rows["Native compile / CTest"] = "build started, tests NOT_RUN"
    g.run("build", "cmake", "--build", build, "--parallel", "4", "--target", *TARGETS, timeout=1200)
    g.begin("artifact-check", f"verify {len(TARGETS)} x64 PE binaries")
    inventory(build, r)
    r.rows["Native compile / CTest"] = "build PASS, tests NOT_RUN"
    args = ["ctest", "--test-dir", build, "-C", "Debug"]
    data = g.run("discovery", *args, "--show-only=json-v1", timeout=30)
    compiler = shutil.which("cl.exe")
    require(compiler, "MSVC compiler disappeared after build")
    validate_discovery(data, build, src, Path(compiler), r.meta)
    report = work / "ctest.xml"
    r.rows["Native compile / CTest"] = "build PASS, tests unconfirmed"
    try:
        g.run(
            "ctest",
            *args,
            "-j1",
            "-V",
            "--timeout",
            "160",
            "--no-tests=error",
            "--output-on-failure",
            "--output-junit",
            report,
            timeout=1200,
        )
    finally:
        if report.is_file() and report.stat().st_size <= 32 << 20:
            r.files["ctest.xml"] = clean_report(report.read_bytes())
    g.begin("test-integrity", "verify all required CTest cases and JUnit outcomes")
    require("ctest.xml" in r.files, "missing or oversized JUnit")
    validate_xml(r.files["ctest.xml"])
    r.rows["Native compile / CTest"] = f"PASS {len(CASES)}/{len(CASES)} including synthetic CPU startup and resident chat"


class Native(Report):
    def problem(self, status, stage, message):
        super().problem(status, stage, f"{message} Command {self.gate.command}")

    def __init__(self):
        super().__init__()
        self.gate = NativeGate()
        self.rows = {
            "Native scope": "Nanshe MSVC x64 Debug, CPU fixture, offline scripted research",
            "Source": "NOT_RUN",
            "Native compile / CTest": "NOT_RUN",
            "Postflight": "NOT_RUN",
            "Trained model / CUDA / VCCC": "NOT_RUN (outside this CPU fixture gate)",
            "History": "15df878 compiler RED and B02 NATIVE_RED retained. Production 0x30 HELD.",
        }
        self.meta = {
            "format": "nanshe.native/1",
            "utc": datetime.now(timezone.utc).isoformat(),
            "python": sys.version,
            "host": platform.platform(),
            "expected": os.getenv("NANSHE_EVIDENCE_REV", ""),
            "configuration": CONFIG,
            "tools": {},
            "artifacts": {},
            "commands": self.gate.commands,
        }
        if self.meta["expected"] and not re.fullmatch("[0-9a-fA-F]{40}", self.meta["expected"]):
            self.meta["expected"] = "invalid"
        self.before = None
        self.admitted = False

    def contents(self):
        members = super().contents()
        meta = {
            **self.meta,
            "rows": self.rows,
            "status": self.result(),
            "issues": self.issues + self.gate.failures,
            "members": {k: {"bytes": len(v), "sha256": sha(v)} for k, v in members.items()},
        }
        members["native.json"] = json.dumps(meta, indent=2, sort_keys=True).encode()
        return members

    def identity_check(self, post):
        name = "postflight" if post else "preflight"
        self.gate.begin(name, "verify clean test HEAD and tree")
        check(local(ROOT / ".git") and (ROOT / ".git").exists(), "Missing local checkout.")
        check(shutil.which("git"), "Git unavailable.")
        head, tree = self.identity(ROOT, "HEAD", name + "-head")
        branch = self.git(ROOT, name + "-branch", "symbolic-ref", "-q", "--short", "HEAD", probe=True)
        dirty = self.gate.run(
            name + "-status",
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
        state = {"head": head, "tree": tree, "branch": branch, "dirty": bool(dirty)}
        self.meta[name] = state
        self.gate.begin(name, "verify clean test HEAD and tree")
        if post:
            if self.before is not None:
                require(self.before == state, "source identity or cleanliness changed during validation")
                self.rows["Postflight"] = (
                    "PASS unchanged" if self.admitted else "unchanged, admission refused"
                )
            return
        self.before = state
        self.head = head
        self.rows["Source"] = f"{head} tree {tree} branch {branch or 'detached'}"
        selected = self.meta["expected"]
        if selected and not re.fullmatch("[0-9a-fA-F]{40}", selected):
            self.meta["expected"] = "invalid"
            raise Blocked("Use one full commit SHA or omit it to pin the current HEAD.")
        self.meta["expected"] = selected.lower() or head
        check(branch == "test", "The local branch must be test. No checkout performed.")
        check(head == self.meta["expected"], "Requested SHA differs from HEAD. Nothing changed.")
        check(not dirty, "Working tree is not clean. Local changes preserved.")
        self.admitted = True


def main():
    environment()
    sys.stdout.reconfigure(errors="backslashreplace")
    for k in (
        "CL",
        "_CL_",
        "CFLAGS",
        "CXXFLAGS",
        "LDFLAGS",
        "CMAKE_TOOLCHAIN_FILE",
        "CMAKE_PROJECT_INCLUDE",
        "CMAKE_GENERATOR_PLATFORM",
        "CMAKE_GENERATOR_TOOLSET",
        "CMAKE_GENERATOR_INSTANCE",
    ):
        os.environ.pop(k, None)
    r = Native()
    dest = None
    with contextlib.redirect_stdout(r.log):
        with r.stage("known-folder"):
            try:
                folder = desktop()
            except (OSError, RuntimeError, Missing) as exc:
                raise Blocked("Windows Desktop Known Folder unavailable.") from exc
            check(
                local(folder) and not folder.is_relative_to(ROOT),
                "Desktop must be a local directory outside the checkout.",
            )
            dest = folder
        with r.stage("source"):
            r.identity_check(False)
        if dest and r.admitted and r.result() == "PASS":
            with r.stage("workspace"):
                work = Path(tempfile.mkdtemp(prefix="NSH-"))
                check(
                    local(work) and not work.is_relative_to(ROOT),
                    "Need local TEMP outside the checkout.",
                )
                r.meta["build_directory"] = str(work)
                if os.getenv("NANSHE_EVIDENCE_PROFILE") == "backend":
                    sys.modules.setdefault("nanshe_native", sys.modules[__name__])
                    from nanshe_backend_evidence import run_backend_profile
                    run_backend_profile(r, work)
                else:
                    campaign(r, work)
                    if os.getenv("NANSHE_EVIDENCE_PROFILE") == "resident":
                        r.gate.begin("resident-inputs", "resolve approved offline Qwen4 and CUDA 12")
                        from resident_native import qualify
                        qualify(r, work, ROOT, digest, verify_pe)
        with r.stage("postflight"):
            try:
                r.identity_check(True)
            except Blocked:
                if r.admitted:
                    raise Refusal("could not verify the original source after execution")
                raise
        pair, recovery = retain_bundle(
            dest,
            r.head[:7] or "unresolved",
            r.gate,
            r.contents,
            family="Nanshe-Native",
            retry_in_place=True,
        )
    if pair and pair[0].parent != dest:
        print("Desktop delivery unavailable. Verified local recovery only.")
    return r.show(pair, recovery)


if __name__ == "__main__":
    status = main()
    boot = os.getenv("NANSHE_B03_BOOT")
    if boot:
        with (Path(boot) / "handled").open("xb") as f:
            f.write(str(status).encode("ascii"))
    sys.exit(status)
