"""Private B02 transcript and bounded, allowlisted console diagnostics."""

import re
import subprocess
import sys
import tempfile
from collections import deque
from contextlib import contextmanager
from pathlib import Path

from gate_privacy import sanitize


class Refusal(RuntimeError):
    """A fixed driver message, never a child process or exception string."""


def require(value, message):
    if not value:
        raise Refusal(message)


# Extract only known diagnostic fields. Never forward a line, filename supplied
# by a child, command argument, exception text or XML message to the console.
MARKERS = re.compile(
    r"\bWin(?:Pair|Security|Witness|Local|Store|Launch|VcccPort)\.(?:cpp|h)"
    r"\([0-9]{1,6}\) rejected, last Win32 status [0-9]{1,10}\b"
    r"|\b(?:Nanshe child exit=[0-9]{1,10} expected=[02]|NSH2 port rejected)\b"
    r"|\bVCCC (?:chat|page|search-open-first) (?:authenticate|negotiate|reserve|submit|receive|"
    r"server end|receipt|retire and verify private snapshot|settled) outcome=[0-9]{1,2} committed=[01]\b"
    r"|\b(?:fatal )?error (?:C|D|LNK|MSB|RC)[0-9]{4}\b"
    r"|CMake Error|Use the Visual Studio x64 Developer Command Prompt|ninja: build stopped"
    r"|working tree is not clean|is not the pinned candidate|git status failed"
    r"|Authentication failed|could not read Username|Could not resolve host|SSL certificate problem"
    r"|not a valid object name|not our ref|does not exist in|repository not found"
    r"|No tests were found|Errors while running CTest|protocol check failed"
    r"|\b[0-9]{1,2} tests failed out of [0-9]{1,2}\b"
)
CASE = re.compile(r"\b(sdp1\.[a-z.]+) (?:\.+\s*\*{3}|\()([A-Za-z _]+)")
STATES = (
    "Failed",
    "Timeout",
    "Exception",
    "Not Run",
    "Skipped",
    "SEGFAULT",
    "BAD_COMMAND",
)


def safe_tail(raw, tests):
    # The full compiler/test transcript remains in the private gate.txt.
    lines = deque(maxlen=10)
    for line in raw[-65536:].decode("utf-8", "replace").splitlines():
        match = CASE.search(line)
        if match and match[1] in tests:
            for state in STATES:
                if match[2].startswith(state):
                    lines.append(match[1] + " " + state)
                    break
        for marker in MARKERS.finditer(line):
            lines.append(marker[0])
    return list(lines)


def display(arg):
    # Only fixed switches, known executables, script names and source pins.
    s = str(arg)
    if s == sys.executable:
        return "python"
    if isinstance(arg, Path):
        return (
            arg.name
            if arg.name
            in (
                "gate_tests.py",
                "nanshe_source_pin.py",
                "vccc_b02_pair.exe",
                "vccc_windows_nsh2_panel_tests.exe",
            )
            else "<path>"
        )
    if s in ("--format=Nanshe %H %T", "--format=VCCC %H %T"):
        return s
    if s.startswith("--format="):
        return "--format=<source-and-tree>"
    if s.startswith("https://"):
        return "<remote>"
    for key in ("B02_ROOT", "B02_PIN", "VCCC_IMGUI_DIR", "Python3_EXECUTABLE"):
        if s.startswith("-D" + key + "="):
            return "-D" + key + "=<verified>"
    if s.startswith("-DVCCC_CLIENT_ROOT="):
        return "-DVCCC_CLIENT_ROOT=<peer>"
    if re.fullmatch(r"[a-f0-9]{40}:.+", s):
        return "<pin>:<peer-blob>"
    if re.fullmatch(r"[a-f0-9]{40}(\^\{commit\})?", s):
        return s
    if s in {
        "git",
        "--version",
        "ninja",
        "cmake",
        "ctest",
        "-C",
        "init",
        "--bare",
        "log",
        "-1",
        "rev-parse",
        "--verify",
        "cat-file",
        "-e",
        "blob",
        "fetch",
        "--no-tags",
        "--depth=1",
        "-B",
        "check",
        "-v",
        "-S",
        "-G",
        "Ninja",
        "-DCMAKE_BUILD_TYPE=Release",
        "-DCMAKE_C_COMPILER=cl",
        "-DCMAKE_CXX_COMPILER=cl",
        "-DB02_ERIDU=ON",
        "-DNANSHE_ENABLE_NET=ON",
        "-DNANSHE_ENABLE_LLAMA=OFF",
        "--build",
        "--parallel",
        "--target",
        "windows_b02_gate",
        "packet_pair",
        "packet_vectors",
        "packet_witness",
        "-j",
        "1",
        "-I",
        "status",
        "--porcelain=v1",
        "-uall",
        "--ignore-submodules=none",
        "ls-tree",
        "-rz",
        "HEAD",
        "--template=",
        "-q",
        "checkout-index",
        "--all",
        "read-tree",
        "update-ref",
        "--no-deref",
        "--path-format=absolute",
        "--git-path",
        "objects",
        "4",
        "--test-dir",
        "--no-tests=error",
        "--output-on-failure",
        "-V",
        "--output-junit",
    }:
        return s
    return "<arg>"


def advice(stage):
    return {
        "source-preflight": "Source verification failed before the build.",
        "source-postflight": "Source verification failed after the run. Results cannot be accepted.",
        "peer-discovery": "The pinned VCCC source was unavailable.",
        "peer-fetch": "The pinned VCCC fetch failed. Check the Git error category.",
        "configure": "The x64 MSVC and Ninja build could not be configured.",
        "build": "Compilation or linking failed. The compiler transcript is retained.",
        "paired-tests": "The paired test run failed. The CTest output is retained.",
        "panel": "Seven launches through the paired ImGui controller did not complete.",
        "inspector": "Stored citation and session isolation checks did not complete.",
        "junit-inventory": "The 11 required tests were not all confirmed.",
        "archive-create": "The ZIP could not be written.",
        "archive-verify": "The ZIP contents did not verify.",
        "sidecar-create": "The checksum file could not be written.",
        "sidecar-verify": "The checksum did not match the saved archive.",
    }.get(
        stage, "This stage did not complete. No further diagnostic command is needed."
    )


class Gate:
    def __init__(self, tests):
        self.tests = tests
        self.failures = []
        self.failed_cases = []
        self.locations = {}
        self.begin("driver")

    def begin(self, stage, command="internal"):
        self.stage = stage
        self.command = command
        self.exit = "n/a"
        self.tail = []

    @contextmanager
    def capture(self):
        try:
            yield
        except (Exception, KeyboardInterrupt) as error:  # noqa: BLE001 - final evidence boundary
            # A failing postflight must never replace an earlier RED.
            if isinstance(error, KeyboardInterrupt):
                self.exit = "interrupted"
                reason = "interrupted by operator"
            elif isinstance(error, Refusal):
                reason = str(error)
            elif isinstance(error, subprocess.TimeoutExpired):
                reason = f"timeout after {error.timeout}s"
            elif isinstance(error, OSError):
                reason = f"{type(error).__name__}, OS error {getattr(error, 'winerror', None) or error.errno}"
            else:
                reason = type(error).__name__
            summary = [
                f"RED stage={self.stage} exit={self.exit} ({reason})",
                "  command: " + self.command,
            ]
            summary.extend("  | " + line for line in self.tail)
            if not self.tail:
                summary.append("  | " + advice(self.stage))
            self.failures.append("\n".join(summary))
            print(self.failures[-1], flush=True)

    def run(self, stage, *args, timeout=300, quiet=False, probe=False):
        self.begin(stage, subprocess.list2cmdline(list(map(display, args))))
        print(f"> [{stage}] {self.command}", flush=True)
        # Keep distinct locations and switches in the private transcript while
        # withholding arbitrary path components, source blobs and credentials.
        detail = [self.locations.get(arg, display(arg)) for arg in args]
        print("argv:", subprocess.list2cmdline(detail))
        # Regular files avoid pipe deadlock, retain both streams on Ctrl+C, and
        # do not wait for grandchildren to close inherited pipes after timeout.
        with tempfile.TemporaryFile() as out, tempfile.TemporaryFile() as err:
            try:
                result = subprocess.run(
                    args,
                    check=False,
                    stdout=out,
                    stderr=err,
                    timeout=timeout,
                    stdin=subprocess.DEVNULL,
                )
                self.exit = result.returncode
            except subprocess.TimeoutExpired:
                self.exit = "timeout"
                raise
            except KeyboardInterrupt:
                self.exit = "interrupted"
                raise
            except OSError:
                self.exit = "not-started"
                raise
            finally:
                out.seek(0)
                err.seek(0)
                data = out.read()
                # Git cat-file stdout can be arbitrary source, never a log stream.
                if not quiet:
                    self.output("stdout", data)
                elif data:
                    print(f"[private Git payload excluded, {len(data)} bytes]")
                self.output("stderr", err.read())
                print(f"< [{stage}] exit={self.exit}", flush=True)
        if probe and self.exit:
            return None
        require(self.exit == 0, "child failed")
        return data

    def output(self, stream, raw):
        if not raw:
            return
        value = sanitize(raw.decode("utf-8", "backslashreplace"))
        self.tail = (self.tail + safe_tail(value.encode(), self.tests))[-10:]
        print(
            f"[{stream} {len(raw)} bytes before sanitization]",
            value,
            sep="\n",
            flush=True,
        )
