"""Windows-owned R05 telemetry, fixture and launcher contract tests.

Does not rerun the historical R04 11/11 or 14/14 campaigns. Does not
implement feature_execution or change production C++, CMake or wire.
"""
from __future__ import annotations

import hashlib
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SCRIPT_DIR = Path(__file__).resolve().parent
FIXTURE_DIR = SCRIPT_DIR / "fixtures" / "nanshe_telemetry_r05"
BUILD = Path(os.environ.get("NANSHE_BUILD", ROOT / "out" / "win-x64-Debug"))
VSDEVCMD = Path(r"C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\VsDevCmd.bat")
GREEN = "[NANSHE] GREEN: Windows CTests completed; runtime and integration acceptance reported separately."
FOOTER = b"\n\n[Verified read-only source, NOT model-generated]\nR05FOOT"


def fail(message: str) -> None:
    print("FAIL " + message)
    raise SystemExit(1)


def run(command: list[str] | str, **kwargs) -> subprocess.CompletedProcess[str]:
    return subprocess.run(command, text=True, capture_output=True, **kwargs)


def vs_cmd(inner: str) -> subprocess.CompletedProcess[str]:
    if not VSDEVCMD.is_file():
        fail("VsDevCmd.bat is missing")
    handle, raw = tempfile.mkstemp(prefix="nanshe-r05-", suffix=".cmd")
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
    src = SCRIPT_DIR / "nanshe_telemetry_r05_contract_test.cpp"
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
    print("PASS compile_r05_contract_test")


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
    footer_payload = b"abc" + FOOTER
    rec = records.get("footer_payload", "")
    digest = hashlib.sha256(footer_payload).hexdigest()
    if f"payload_sha256={digest}" not in rec:
        fail("independent footer digest")
    if f"payload_bytes={len(footer_payload)}" not in rec:
        fail("footer payload byte count")
    if hashlib.sha256(b"abc").hexdigest() in rec:
        fail("footer record used the body-only digest")
    print("PASS independent_digest_footer_payload")
    golden = records.get("compat_b02_golden", "")
    if "payload_sha256=ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad" not in golden:
        fail("compatibility golden digest")
    print("PASS independent_digest_compat_golden")


def check_negative_fixture_control(records: dict[str, str]) -> None:
    rec = records.get("footer_payload", "")
    forged = rec.replace(
        "edf0734cc6c5e7f968f73bafec483723a31a0feb4d0d8d0452303bdde722829a",
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
    )
    want = (FIXTURE_DIR / "footer_payload.record").read_text(encoding="utf-8").strip()
    if forged == want or forged == rec:
        fail("negative fixture control did not change the digest")
    print("PASS negative_fixture_body_digest_rejected")


def check_source_hold() -> None:
    hits = []
    for path in (ROOT / "src").rglob("*"):
        if path.suffix.lower() in {".cpp", ".h", ".hpp"} and "feature_execution" in path.read_text(
            encoding="utf-8", errors="replace"
        ):
            hits.append(str(path.relative_to(ROOT)))
    if hits:
        fail("feature_execution unexpectedly present: " + ", ".join(hits))
    print("PASS feature_execution_absent_from_src")
    pipe = (ROOT / "src" / "platform" / "windows" / "NansheModelPipeMain.cpp").read_text(encoding="utf-8")
    if 'NANSHE_SOURCE_COMMIT "unknown"' not in pipe or 'NANSHE_SOURCE_REASON "not-configured"' not in pipe:
        fail("nsh1-source unknown fallback missing")
    print("PASS nsh1_source_unknown_fallback")
    bicp = (ROOT / "src" / "bicp" / "Pipeline.cpp").read_text(encoding="utf-8")
    if "token_estimate" not in bicp or "bytes / 2 + 1" not in bicp:
        fail("BICP estimate source missing")
    print("PASS bicp_estimate_is_not_a_completion_field")


def launcher(args: list[str], env: dict[str, str]) -> subprocess.CompletedProcess[str]:
    merged = os.environ.copy()
    merged.update(env)
    return run(["cmd", "/c", str(SCRIPT_DIR / "nanshe.bat"), *args], cwd=str(ROOT), env=merged)


def configure_scratch(scratch: Path, cmake_body: str) -> None:
    (scratch / "CMakeLists.txt").write_text(cmake_body, encoding="utf-8", newline="\n")
    cfg = vs_cmd(f'cmake -S "{scratch}" -B "{scratch}" -G Ninja -DCMAKE_BUILD_TYPE=Debug')
    if cfg.returncode != 0:
        print(cfg.stdout + cfg.stderr)
        fail("scratch configure")


def check_launcher_zero_tests() -> None:
    scratch = Path(tempfile.mkdtemp(prefix="nanshe-r05-zero-"))
    try:
        configure_scratch(
            scratch,
            "cmake_minimum_required(VERSION 3.15)\n"
            "project(nanshe_r05_zero NONE)\n"
            "enable_testing()\n",
        )
        logs = scratch / "logs with spaces"
        logs.mkdir()
        done = launcher(["tests"], {"NANSHE_BUILD": str(scratch), "NANSHE_LOG_DIR": str(logs)})
        out = done.stdout + done.stderr
        if done.returncode != 4:
            print(out)
            fail(f"zero tests expected exit 4, got {done.returncode}")
        if GREEN in out:
            fail("zero tests printed GREEN")
        if "Zero registered CTest cases" not in out:
            print(out)
            fail("zero tests error text")
        print("PASS launcher_zero_tests")
        print("PASS launcher_log_dir_with_spaces")
    finally:
        shutil.rmtree(scratch, ignore_errors=True)


def check_compatibility_golden_ctest() -> None:
    done = run(
        [
            "ctest",
            "--test-dir",
            str(BUILD),
            "-R",
            r"^nanshe\.response_ceiling\.b02_record_field_order_stable$",
            "--output-on-failure",
        ]
    )
    sys.stdout.write(done.stdout)
    if done.returncode != 0:
        fail("compatibility golden CTest")
    print("PASS compatibility_b02_field_order_stable")


def main() -> int:
    check_source_hold()
    work = Path(tempfile.mkdtemp(prefix="nanshe-r05-contract-"))
    try:
        exe = work / "nanshe_telemetry_r05_contract_test.exe"
        compile_contract_test(exe)
        done = run([str(exe)])
        sys.stdout.write(done.stdout)
        sys.stderr.write(done.stderr)
        if done.returncode != 0:
            fail(f"contract test rc={done.returncode}")
        records = parse_records(done.stdout)
        for name in ("compat_b02_golden", "footer_payload", "cancelled_empty_error"):
            check_fixture(name, records)
        check_independent_digests(records)
        check_negative_fixture_control(records)
        check_launcher_zero_tests()
        check_compatibility_golden_ctest()
    finally:
        shutil.rmtree(work, ignore_errors=True)
    print("GREEN nanshe_telemetry_r05_contract_tests")
    return 0


if __name__ == "__main__":
    sys.exit(main())
