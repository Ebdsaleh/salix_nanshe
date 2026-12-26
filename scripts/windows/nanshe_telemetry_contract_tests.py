"""Windows-owned NSH1 completion telemetry gap tests for NANSHE-GROK-WIN-R04.

Runs against already-built portable libraries. Does not edit production C++,
CMake, NSH1/NSH2 wire or VCCC. Does not implement feature_execution.
"""
from __future__ import annotations

import hashlib
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SCRIPT_DIR = Path(__file__).resolve().parent
FIXTURE_DIR = SCRIPT_DIR / "fixtures" / "nanshe_telemetry_r04"
BUILD = Path(os.environ.get("NANSHE_BUILD", ROOT / "out" / "win-x64-Debug"))
VSDEVCMD = Path(r"C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\VsDevCmd.bat")
GREEN = "[NANSHE] GREEN: Windows CTests completed; runtime and integration acceptance reported separately."
OLD_BANNER = "model daemon still not implemented"
SOURCE_STAMP = re.compile(
    r"\[Nanshe\] nsh1-source v=1 commit=([0-9a-f]{40}|unknown) reason="
    r"(clean|dirty|git-missing|git-timeout|git-failed|not-a-repository|wrong-root|bad-head|not-configured) "
    r"kind=build-time"
)


def fail(message: str) -> None:
    print("FAIL " + message)
    raise SystemExit(1)


def run(command: list[str] | str, **kwargs) -> subprocess.CompletedProcess[str]:
    return subprocess.run(command, text=True, capture_output=True, **kwargs)


def vs_cmd(inner: str) -> subprocess.CompletedProcess[str]:
    if not VSDEVCMD.is_file():
        fail("VsDevCmd.bat is missing")
    handle, raw = tempfile.mkstemp(prefix="nanshe-r04-", suffix=".cmd")
    os.close(handle)
    script = Path(raw)
    script.write_text(
        "@echo off\r\n"
        f'call "{VSDEVCMD}" -arch=amd64 -host_arch=amd64 >nul\r\n'
        "if errorlevel 1 exit /b 1\r\n"
        f"{inner}\r\n"
        "exit /b %ERRORLEVEL%\r\n",
        encoding="utf-8",
    )
    try:
        return run(["cmd", "/c", str(script)], cwd=str(ROOT))
    finally:
        script.unlink(missing_ok=True)


def compile_contract_test(exe: Path) -> None:
    src = SCRIPT_DIR / "nanshe_telemetry_contract_test.cpp"
    libs = [
        BUILD / "nanshe_transport_v2.lib",
        BUILD / "nanshe_adaptive.lib",
        BUILD / "salix_datapacket.lib",
    ]
    for lib in libs:
        if not lib.is_file():
            fail(f"missing library {lib}")
    obj_dir = exe.parent
    obj_dir.mkdir(parents=True, exist_ok=True)
    include = ROOT / "src"
    lib_args = " ".join(f'"{lib}"' for lib in libs)
    inner = (
        f'cl /nologo /std:c++17 /EHsc /W4 /MDd /I "{include}" /Fe:"{exe}" /Fo"{obj_dir}/" '
        f'"{src}" /link {lib_args}'
    )
    done = vs_cmd(inner)
    sys.stdout.write(done.stdout)
    sys.stderr.write(done.stderr)
    if done.returncode != 0 or not exe.is_file():
        fail(f"contract test compile failed rc={done.returncode}")
    print("PASS compile_contract_test")


def parse_records(output: str) -> dict[str, str]:
    records: dict[str, str] = {}
    for line in output.splitlines():
        if line.startswith("RECORD "):
            _, name, rec = line.split(" ", 2)
            records[name] = rec
    return records


def check_fixture(name: str, records: dict[str, str]) -> None:
    path = FIXTURE_DIR / f"{name}.record"
    want = path.read_text(encoding="utf-8").replace("\r\n", "\n").strip()
    got = records.get(name, "")
    if got != want:
        print("got:  " + got)
        print("want: " + want)
        fail(f"fixture {name}")
    print("PASS fixture_" + name)


def check_independent_digests(records: dict[str, str]) -> None:
    cancelled = (
        b"abc\n\n[Nanshe: response incomplete: cancelled, stop=cancelled; 3 of 3 bytes shown]"
    )
    utf8 = "café\r\npath C:\\Users\\someone\\notes.txt".encode("utf-8")
    expect = {
        "accepted_zero": hashlib.sha256(b"z").hexdigest(),
        "cancelled_prefix": hashlib.sha256(cancelled).hexdigest(),
        "utf8_crlf_path": hashlib.sha256(utf8).hexdigest(),
    }
    for name, digest in expect.items():
        rec = records.get(name, "")
        if f"payload_sha256={digest}" not in rec:
            fail(f"independent digest {name}")
        print("PASS independent_digest_" + name)
    utf8_rec = records.get("utf8_crlf_path", "")
    if f"payload_bytes={len(utf8)}" not in utf8_rec:
        fail("utf8 payload byte count")
    print("PASS utf8_payload_byte_count")


def check_source_contracts() -> None:
    pipe = (ROOT / "src" / "platform" / "windows" / "NansheModelPipeMain.cpp").read_text(encoding="utf-8")
    if "nsh1-source v=1 commit=" not in pipe or "kind=build-time" not in pipe:
        fail("nsh1-source format missing from model-pipe source")
    print("PASS nsh1_source_format_in_source")
    hits = []
    for path in (ROOT / "src").rglob("*"):
        if path.suffix.lower() in {".cpp", ".h", ".hpp"} and "feature_execution" in path.read_text(encoding="utf-8", errors="replace"):
            hits.append(str(path.relative_to(ROOT)))
    if hits:
        fail("feature_execution unexpectedly present: " + ", ".join(hits))
    print("PASS feature_execution_absent_from_src")
    bat = (SCRIPT_DIR / "nanshe.bat").read_bytes()
    if b"\r\n" in bat:
        fail("nanshe.bat is not LF")
    text = bat.decode("utf-8")
    if GREEN not in text:
        fail("truthful success banner missing")
    if OLD_BANNER in text:
        fail("misleading success banner still present")
    print("PASS launcher_banner_static")


def launcher(args: list[str], env: dict[str, str]) -> subprocess.CompletedProcess[str]:
    merged = os.environ.copy()
    merged.update(env)
    return run(["cmd", "/c", str(SCRIPT_DIR / "nanshe.bat"), *args], cwd=str(ROOT), env=merged)


def check_launcher_missing_cache() -> None:
    missing = Path(tempfile.mkdtemp(prefix="nanshe-r04-missing-"))
    try:
        done = launcher(["tests"], {"NANSHE_BUILD": str(missing), "NANSHE_LOG_DIR": str(missing / "logs")})
        out = done.stdout + done.stderr
        if done.returncode != 2:
            print(out)
            fail(f"missing cache expected exit 2, got {done.returncode}")
        if GREEN in out:
            fail("missing cache printed GREEN")
        if "No configured CMake build" not in out:
            print(out)
            fail("missing cache error text")
        print("PASS launcher_missing_cache")
    finally:
        shutil.rmtree(missing, ignore_errors=True)


def check_launcher_forced_fail() -> None:
    scratch = Path(tempfile.mkdtemp(prefix="nanshe-r04-fail-"))
    try:
        (scratch / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.15)\n"
            "project(nanshe_r04_forced_fail NONE)\n"
            "enable_testing()\n"
            "add_test(NAME nanshe.r04.forced_fail COMMAND ${CMAKE_COMMAND} -E false)\n",
            encoding="utf-8",
            newline="\n",
        )
        cfg = vs_cmd(f'cmake -S "{scratch}" -B "{scratch}" -G Ninja -DCMAKE_BUILD_TYPE=Debug')
        if cfg.returncode != 0:
            print(cfg.stdout + cfg.stderr)
            fail("forced-fail configure")
        logs = scratch / "logs"
        logs.mkdir()
        done = launcher(["tests"], {"NANSHE_BUILD": str(scratch), "NANSHE_LOG_DIR": str(logs)})
        out = done.stdout + done.stderr
        if done.returncode == 0:
            print(out)
            fail("forced CTest failure returned 0")
        if GREEN in out:
            fail("forced CTest failure printed GREEN")
        if "[NANSHE] RED: CTest failed." not in out:
            print(out)
            fail("forced CTest failure missing RED line")
        print("PASS launcher_forced_fail")
    finally:
        shutil.rmtree(scratch, ignore_errors=True)


def check_existing_subset() -> None:
    telemetry = run(["ctest", "--test-dir", str(BUILD), "-L", "telemetry", "--output-on-failure"])
    sys.stdout.write(telemetry.stdout)
    if telemetry.returncode != 0:
        fail("existing telemetry CTests")
    print("PASS existing_telemetry_ctest")
    windows = run(
        ["ctest", "--test-dir", str(BUILD), "-R", r"nanshe\.windows_(pipe|process)\.", "--output-on-failure"]
    )
    sys.stdout.write(windows.stdout)
    if windows.returncode != 0:
        fail("Windows pipe/process CTests")
    print("PASS windows_pipe_process_ctest")


def check_stale_model_pipe_stamp() -> None:
    exe = ROOT / "out" / "win-x64-Debug-llama" / "nanshe-model-pipe.exe"
    if not exe.is_file():
        print("SKIP model_pipe_stamp binary absent")
        return
    blob = exe.read_bytes()
    match = re.search(rb"\[Nanshe\] nsh1-source v=1 commit=([0-9a-f]{40}|unknown) reason=([a-z-]+) kind=build-time", blob)
    if not match:
        fail("model-pipe binary lacks nsh1-source stamp")
    commit = match.group(1).decode("ascii")
    reason = match.group(2).decode("ascii")
    head = run(["git", "-C", str(ROOT), "rev-parse", "HEAD"]).stdout.strip()
    dirty = run(["git", "-C", str(ROOT), "status", "--porcelain"]).stdout.strip()
    print(f"OBSERVED model_pipe_stamp commit={commit} reason={reason} head={head} dirty={bool(dirty)}")
    if commit != "unknown" and commit != head:
        print("NOTE stale configure-time stamp; nsh1-source is not runtime attestation")
    print("PASS model_pipe_stamp_format")


def main() -> int:
    check_source_contracts()
    work = Path(tempfile.mkdtemp(prefix="nanshe-r04-contract-"))
    try:
        exe = work / "nanshe_telemetry_contract_test.exe"
        compile_contract_test(exe)
        done = run([str(exe)])
        sys.stdout.write(done.stdout)
        sys.stderr.write(done.stderr)
        if done.returncode != 0:
            fail(f"contract test rc={done.returncode}")
        records = parse_records(done.stdout)
        for name in ("accepted_zero", "untyped_unknown", "cancelled_prefix", "refused_error", "utf8_crlf_path"):
            check_fixture(name, records)
        check_independent_digests(records)
        check_launcher_missing_cache()
        check_launcher_forced_fail()
        check_existing_subset()
        check_stale_model_pipe_stamp()
    finally:
        shutil.rmtree(work, ignore_errors=True)
    print("GREEN nanshe_telemetry_contract_tests")
    return 0


if __name__ == "__main__":
    sys.exit(main())
