"""Explicit offline B03 witness. No production admission, model or active checkout update."""

import contextlib
import ctypes
import io
import json
import os
import shutil
import signal
import sys
import tempfile
import uuid
import xml.etree.ElementTree as ET
from datetime import datetime, timezone
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import b03_desktop as gui
import b03_sources as source
import eridu
from b03_sources import NANSHE, ROOT, VCCC, Missing
from gate_diagnostics import Gate, Refusal, require, safe_tail
from gate_evidence import retain_bundle, sha
from gate_privacy import clean_report

JOURNEY = "B02_PANEL processes=7 committed=5 supplied=3 cancelled=1 failed=1 scripted=2 STATUS PASS"
INSPECTOR = "NSH2_PANEL saved citation and conversation isolation STATUS PASS"
HOLD = "Historical B02 NATIVE_RED at 2ad21f9 exit 8. Production and 0x30 shipping HELD."
BINARIES = (
    "VirtualCompanyCommandCentre",
    "nanshe-packet",
    "vccc_b02_pair",
    "vccc_windows_nsh2_panel_tests",
)


def desktop():
    """Ask the shell once. A failed lookup cannot authorize a guessed destination."""
    if sys.platform != "win32":
        raise Missing("SHGetKnownFolderPath requires Windows")
    guid = (ctypes.c_ubyte * 16).from_buffer_copy(
        uuid.UUID("b4bfcc3a-db2c-424c-b029-7fe99a87c641").bytes_le
    )
    get = ctypes.WinDLL("shell32").SHGetKnownFolderPath
    get.argtypes = [
        ctypes.c_void_p,
        ctypes.c_uint32,
        ctypes.c_void_p,
        ctypes.POINTER(ctypes.c_void_p),
    ]
    get.restype = ctypes.c_int32
    release = ctypes.WinDLL("ole32").CoTaskMemFree
    release.argtypes = [ctypes.c_void_p]
    release.restype = None
    result = ctypes.c_void_p()
    try:
        hr = get(ctypes.byref(guid), 0, None, ctypes.byref(result))
        if hr or not result.value:
            raise Missing(f"Desktop lookup failed HRESULT 0x{hr & 0xFFFFFFFF:08X}")
        path = Path(ctypes.wstring_at(result))
        if not path.is_absolute() or not path.is_dir():
            raise Missing("Windows Desktop unavailable")
        return path
    finally:
        if result.value:
            release(result)


def host():
    if (
        sys.platform != "win32"
        or sys.maxsize <= 2**32
        or os.getenv("VSCMD_ARG_TGT_ARCH", "x64").lower() not in ("x64", "amd64")
    ):
        raise Missing(
            "requires Windows x64 Python and an x64 Visual Studio Developer Command Prompt"
        )
    for tool in ("git", "cmake", "ctest", "ninja", "cl.exe", "link.exe", "rc.exe"):
        if not shutil.which(tool):
            raise Missing("developer tool unavailable: " + tool)


class Witness(Gate):
    def __init__(self, driver):
        super().__init__(eridu.TESTS)
        self.log = io.StringIO()
        self.files = {}
        self.blocked = []
        self.executions = []
        self.keep_work = False
        self.parser_passed = False
        self.console = sys.stdout
        self.meta = {
            "format": "Nanshe-B03-Windows-v1",
            "started_utc": datetime.now(timezone.utc).isoformat(),
            "driver": driver,
            "driver_tree": None,
            "nanshe": NANSHE[0],
            "nanshe_tree": NANSHE[1],
            "vccc": VCCC[0],
            "vccc_tree": VCCC[1],
            "mode": "fixture only, offline and scripted",
            "historical": HOLD,
            "required": sorted(eridu.TESTS),
            "stages": dict.fromkeys(
                (
                    "preflight",
                    "parser",
                    "build",
                    "tests",
                    "panel",
                    "inspector",
                    "gui",
                    "receipt",
                    "postflight",
                ),
                "NOT RUN",
            ),
            "commands": self.executions,
        }

    def output(self, stream, raw):
        if self.stage == "parser-self-tests" and stream == "stderr":
            self.parser_passed = b"Ran 5 tests in " in raw and raw.splitlines()[
                -1:
            ] == [b"OK"]
        super().output(stream, raw)

    def run(self, stage, *args, **kwargs):
        if stage in (
            "parser-self-tests",
            "configure",
            "build",
            "paired-tests",
            "panel",
            "inspector",
        ):
            print("B03", stage, flush=True, file=self.console)
        try:
            return super().run(stage, *args, **kwargs)
        finally:
            self.executions.append(
                {"stage": stage, "command": self.command, "exit": self.exit}
            )

    @contextlib.contextmanager
    def boundary(self):
        with self.capture():
            try:
                yield
            except Missing as exc:
                msg = f"BLOCKED stage={self.stage} exit={self.exit} ({exc})\n  command: {self.command}"
                self.blocked.append(msg)
                print(msg)

    def status(self):
        return "RED" if self.failures else "BLOCKED" if self.blocked else "PASS"

    def contents(self):
        state = self.status()
        members = {
            **self.files,
            "gate.txt": (
                self.log.getvalue() + "\n" + HOLD + "\n" + state + "\n"
            ).encode("utf-8"),
        }
        info = {
            **self.meta,
            "result": state,
            "issues": self.blocked + self.failures,
            "failed_or_incomplete": self.failed_cases,
            "files": {
                k: {"sha256": sha(d), "bytes": len(d)} for k, d in members.items()
            },
        }
        members["manifest.json"] = json.dumps(info, indent=2, sort_keys=True).encode()
        return members

    def mark(self, key):
        self.meta["stages"][key] = "PASS"


def inventory(data):
    eridu.validate(io.BytesIO(data))
    suite = ET.fromstring(data)
    require(
        suite.tag == "testsuite"
        and suite.get("tests") == "11"
        and all(
            suite.get(k, "0") == "0"
            for k in ("failures", "errors", "disabled", "skipped")
        )
        and len(suite.findall("testcase")) == 11
        and not any(
            suite.findall(".//" + bad) for bad in ("skipped", "error", "failure")
        ),
        "inconsistent CTest summary",
    )
    for case in suite.findall("testcase"):
        name = case.get("name")
        lines = (case.findtext("system-out") or "").splitlines()
        if name == "sdp1.windows.vccc":
            routes = ["chat"] * 5 + ["search-open-first"] * 2 + ["page"] * 3 + ["chat"]
            outcomes = [1, 1, 1, 5, 4, 3, 1, 1, 3, 3, 1]
            expected = [
                f"VCCC {r} settled outcome={o} committed={int(o == 1)}"
                for r, o in zip(routes, outcomes)
            ]
            require(
                [line for line in lines if line.startswith("VCCC ")] == expected,
                "VCCC exchanges missing or inconsistent",
            )
            faults = (
                "receive",
                "server end",
                "receipt",
                "retire and verify private snapshot",
            )
            require(
                [line for line in lines if line.startswith("PASS VCCC uncertain")]
                == [f"PASS VCCC uncertain at {f}, no history promoted" for f in faults],
                "VCCC lost-receipt controls incomplete",
            )
        else:
            marker = {
                "sdp1.vectors": "PASS NSH2 framing, SDP1 mutations, caps, cancellation and refusal vectors",
                "sdp1.golden": "PASS complete and cancelled wire vectors",
            }.get(name, "PASS controller " + name.split(".")[-1])
            require(lines.count(marker) == 1, "missing execution marker for " + name)


def tests(g, build, work):
    xml = work / "ctest.xml"
    with g.capture():
        g.run(
            "paired-tests",
            "ctest",
            "--test-dir",
            build / "b02",
            "-j",
            "1",
            "--no-tests=error",
            "--output-on-failure",
            "-V",
            "--output-junit",
            xml,
            timeout=1200,
        )
    g.begin(
        "junit-inventory",
        "verify CTest names, statuses, receipts and execution markers",
    )
    g.failed_cases = sorted(eridu.TESTS)
    if xml.is_file():
        raw = xml.read_bytes()
        g.files["ctest.xml"] = clean_report(raw)
        try:
            cases = ET.fromstring(g.files["ctest.xml"]).findall(".//testcase")
        except ET.ParseError:
            cases = []
        g.failed_cases = sorted(
            eridu.TESTS - {c.get("name") for c in cases if eridu.complete(c)}
        )
        # Keep diagnostics for the actual failure even after more passing tests
        # have displaced it from the bounded end of the CTest stream.
        details = {}
        for case in cases:
            name = case.get("name")
            if name in g.failed_cases:
                markers = safe_tail(" ".join(case.itertext()).encode(), eridu.TESTS)
                if markers:
                    details[name] = markers
        g.meta["case_diagnostics"] = details
        inventory(raw)
    else:
        raise Refusal("CTest did not write the required JUnit file")
    if not g.failures:
        g.mark("tests")


def binaries(build):
    out = build / "bin/Release"
    programs = [out / (name + ".exe") for name in BINARIES]
    programs.extend(
        build / "b02" / (name + ".exe")
        for name in ("packet_vectors", "packet_pair", "packet_witness")
    )
    digests = {}
    for path in programs:
        require(
            path.is_file()
            and not path.is_symlink()
            and 64 <= path.stat().st_size <= 256 << 20,
            "missing or invalid " + path.name,
        )
        data = path.read_bytes()
        pe = int.from_bytes(data[60:64], "little")
        require(
            data[:2] == b"MZ"
            and data[pe : pe + 6] == b"PE\0\0\x64\x86"
            and data[pe + 24 : pe + 26] == b"\x0b\x02",
            "expected x64 PE32+ " + path.name,
        )
        digests[path.name] = sha(data)
        print(path.name, digests[path.name])
    return digests


def exercise(g, work):
    n, v, build = work / "n", work / "v", work / "b"
    contract = n / "integration/nsh2_sdp1"
    g.run(
        "parser-self-tests",
        sys.executable,
        "-B",
        contract / "gate_tests.py",
        "-v",
        timeout=60,
    )
    require(g.parser_passed, "the five native inventory parser checks did not all pass")
    g.mark("parser")
    g.run(
        "configure",
        "cmake",
        "-S",
        v / "scripts/windows/b02",
        "-B",
        build,
        "-G",
        "Ninja",
        "-DCMAKE_BUILD_TYPE=Release",
        "-DCMAKE_C_COMPILER=cl",
        "-DCMAKE_CXX_COMPILER=cl",
        "-DPython3_EXECUTABLE=" + sys.executable,
        "-DB02_ROOT=" + str(n),
        "-DB02_PIN=" + NANSHE[0],
        "-DVCCC_CLIENT_ROOT=" + str(v),
        "-DVCCC_IMGUI_DIR=" + str(work / "img"),
        "-DNANSHE_ENABLE_LLAMA=OFF",
        timeout=300,
    )
    g.run(
        "build",
        "cmake",
        "--build",
        build,
        "--parallel",
        "4",
        "--target",
        "windows_b02_gate",
        "packet_vectors",
        "packet_pair",
        "packet_witness",
        timeout=1800,
    )
    g.begin("binary-preflight", "verify seven x64 products")
    g.meta["binary_sha256"] = binaries(build)
    g.mark("build")
    tests(g, build, work)
    if g.failures:
        return
    products = build / "bin/Release"
    data = g.run(
        "panel",
        products / "vccc_b02_pair.exe",
        work / "pair",
        work / "inspector",
        timeout=180,
    )
    require(
        data.decode("utf-8", "replace").splitlines()[-1:] == [JOURNEY],
        "missing seven-launch panel receipt",
    )
    g.mark("panel")
    data = g.run(
        "inspector",
        products / "vccc_windows_nsh2_panel_tests.exe",
        work / "inspector",
        timeout=90,
    )
    require(
        INSPECTOR in data.decode("utf-8", "replace").splitlines(),
        "missing saved-panel receipt",
    )
    g.mark("inspector")
    gui.attended(g, work, products)


def campaign(g, work):
    peer = Path(
        os.getenv("VCCC_ROOT", str(ROOT.parent / "VirtualCompanyCommandCentre"))
    )
    driver = g.meta["driver"]
    g.begin("local-paths", "resolve local source paths")
    if not all(source.local(p) for p in (peer, ROOT, work)):
        raise Missing("require local non-redirected source and scratch directories")
    for path, label in [(ROOT, "launcher"), (peer, "VCCC"), (work, "scratch")]:
        g.locations[path] = f"<{label}>"
    g.meta["driver_tree"] = source.exact(
        g, "driver-pre", ROOT, (driver, None), driver=True
    )
    n, v = work / "n", work / "v"
    with g.boundary():
        source.stage(g, ROOT, n, NANSHE, "Nanshe")
        source.stage(g, peer, v, VCCC, "VCCC")
        source.imgui(g, v, work / "img", source.imgui_root(peer))
        g.mark("preflight")
        for tool in ("git", "cmake", "ctest", "ninja"):
            g.run(tool + "-version", tool, "--version", timeout=30)
        exercise(g, work)
    previous = len(g.failures)
    if g.meta["stages"]["preflight"] == "PASS":
        for name, folder, pin in (("Nanshe", n, NANSHE), ("VCCC", v, VCCC)):
            with g.capture():
                source.exact(g, name + "-postflight", folder, pin)
        with g.capture():
            source.imgui(g, v, work / "img")
        if "binary_sha256" in g.meta:
            with g.capture():
                g.begin("binary-postflight", "verify unchanged x64 products")
                require(
                    binaries(work / "b") == g.meta["binary_sha256"],
                    "binary changed during witness",
                )
    source.exact(g, "driver-post", ROOT, (driver, g.meta["driver_tree"]), driver=True)
    if len(g.failures) == previous and g.meta["stages"]["preflight"] == "PASS":
        g.mark("postflight")


def main():
    # With redirected handles Windows defaults to the active code page.
    # The delegating VCCC launcher reads UTF-8, including redirected paths.
    if not sys.stdout.isatty() and hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(
            encoding="utf-8", errors="backslashreplace", line_buffering=True
        )
    if hasattr(signal, "SIGBREAK"):
        signal.signal(signal.SIGBREAK, signal.default_int_handler)
    pin = eridu.pin_label(os.environ.get("NANSHE_B03_PIN", ""))
    g = Witness(pin)
    dest = None
    print(
        "Nanshe B03 offline fixture. Preparing isolated sources and evidence.",
        flush=True,
    )
    with contextlib.redirect_stdout(g.log):
        print(json.dumps(g.meta, sort_keys=True))
        print("Driver module SHA-256", sha(Path(__file__).read_bytes()))
        print("Python", sys.version_info[:3])
        # Best-effort provenance even if a native prerequisite is missing.
        source.offline()
        if shutil.which("git") and source.local(ROOT):
            with g.capture():
                identity = source.git(
                    g, ROOT, "local-driver", "log", "-1", "--format=%H %T", probe=True
                )
                if identity:
                    info = identity.decode("ascii").split()
                    if len(info) == 2 and all(
                        eridu.pin_label(x) != "INVALID" for x in info
                    ):
                        g.meta["observed_driver"], g.meta["observed_tree"] = info
                        print("Observed launcher source", *info)
        with g.boundary():
            g.begin("known-folder", "SHGetKnownFolderPath(FOLDERID_Desktop)")
            dest = desktop()
            g.begin("arguments", "nanshe.bat qualify-b03 <driver SHA>")
            if pin == "INVALID":
                raise Missing("expected one full lowercase B04 driver commit")
            g.begin("platform", "x64 VS tools and Python")
            host()
            if g.failures:
                raise Missing("launcher source probe failed")
            g.begin("workspace", "create private disposable build directory")
            tmp = tempfile.mkdtemp(prefix="B03-")
            try:
                with g.boundary():
                    campaign(g, Path(tmp).resolve())
            finally:
                if not g.keep_work:
                    with g.capture():
                        g.begin("workspace-cleanup", "remove disposable witness files")
                        shutil.rmtree(tmp)
            if not g.failures and not g.blocked:
                require(
                    set(g.meta["stages"].values()) == {"PASS"},
                    "candidate did not complete every gate",
                )
        pair, recovery = retain_bundle(
            dest,
            "2a18384-df058bc",
            g,
            g.contents,
            family="Nanshe-B03",
            retry_in_place=True,
        )
    print("NANSHE B03", g.status())
    print("Driver", pin, "tree", g.meta["driver_tree"] or "unverified")
    print("Nanshe", NANSHE[0], "VCCC", VCCC[0])
    if g.status() == "PASS":
        print("11/11 native CTests, 7 panel launches and attended recall verified.")
    for issue in g.blocked + g.failures:
        print(issue)
    if g.failed_cases:
        print("Failed or incomplete CTests:", ", ".join(g.failed_cases))
    for case, markers in g.meta.get("case_diagnostics", {}).items():
        print(case, " | ".join(markers))
    print(HOLD)
    if pair:
        archive, side, digest = pair
        print(
            "Verified Desktop ZIP"
            if dest and archive.parent == dest
            else "Desktop unavailable. Local recovery ZIP",
            archive,
        )
        print("SHA-256 file", side)
        print("SHA-256", digest)
        print("Use Add files. Paste this path into File name. Attach only the ZIP.")
        print(archive)
    else:
        print("No verified ZIP. Recovery storage:", recovery or "unavailable")
    print("Nothing was uploaded.")
    # Only signal a handled outcome after the evidence / recovery report.
    # Exit 2 alone cannot distinguish an interpreter error from BLOCKED.
    boot = os.environ.get("NANSHE_B03_BOOT")
    if boot:
        with (Path(boot) / "handled").open("xb") as marker:
            marker.write(g.status().encode("ascii"))
    if any("exit=interrupted" in error for error in g.failures):
        return 130
    return {"RED": 1, "BLOCKED": 2, "PASS": 0}[g.status()]


if __name__ == "__main__":
    sys.exit(main())
