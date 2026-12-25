"""Private B02 transcript and bounded, allowlisted console diagnostics."""

import re
import subprocess
import sys
from collections import deque
from contextlib import contextmanager
from pathlib import Path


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
            if arg.name in ("gate_tests.py", "nanshe_source_pin.py")
            else "<path>"
        )
    if s.startswith("--format="):
        return "--format=<source-and-tree>"
    if s.startswith("https://"):
        return "<remote>"
    if s.startswith("-DVCCC_CLIENT_ROOT="):
        return "-DVCCC_CLIENT_ROOT=<peer>"
    if re.fullmatch(r"[a-f0-9]{40}:.+", s):
        return "<pin>:<peer-blob>"
    if re.fullmatch(r"[a-f0-9]{40}(\^\{commit\})?", s):
        return s
    if s in {
        "git",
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
        "4",
        "--test-dir",
        "--no-tests=error",
        "--output-on-failure",
        "-V",
        "--output-junit",
    }:
        return s
    return "<arg>"


class Gate:
    def __init__(self, tests):
        self.tests = tests
        self.failures = []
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
        except Exception as error:  # noqa: BLE001 - preserve evidence even on unexpected driver errors
            # A failing postflight must never replace an earlier RED.
            if isinstance(error, Refusal):
                reason = str(error)
            elif isinstance(error, subprocess.TimeoutExpired):
                reason = f"timeout after {error.timeout}s"
            elif isinstance(error, OSError):
                reason = f"OS error {getattr(error, 'winerror', None) or error.errno}"
            else:
                reason = type(error).__name__
            summary = [
                f"RED stage={self.stage} exit={self.exit} ({reason})",
                "  command: " + self.command,
            ]
            summary.extend("  | " + line for line in self.tail)
            if not self.tail:
                summary.append("  | No recognized diagnostic. See private gate.txt.")
            self.failures.append("\n".join(summary))
            print(self.failures[-1], flush=True)

    def run(self, stage, *args, timeout=300, quiet=False, probe=False):
        self.begin(stage, " ".join(map(display, args)))
        print(f"> [{stage}] {self.command}", flush=True)
        try:
            result = subprocess.run(
                args,
                check=False,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE if quiet else subprocess.STDOUT,
                timeout=timeout,
                stdin=subprocess.DEVNULL,
            )
        except subprocess.TimeoutExpired as error:
            self.exit = "timeout"
            self.output(error.stderr if quiet else error.stdout, quiet)
            raise
        except OSError:
            self.exit = "not-started"
            raise
        self.exit = result.returncode
        self.output(result.stderr if quiet else result.stdout, quiet)
        print(f"< [{stage}] exit={self.exit}", flush=True)
        if probe and self.exit:
            return None
        require(self.exit == 0, "child failed")
        return result.stdout

    def output(self, raw, quiet):
        if not raw:
            return
        self.tail = safe_tail(raw, self.tests)
        # A quiet Git command can return source bytes, credentials or URLs.
        if not quiet:
            print(raw.decode("utf-8", "replace"), flush=True)
