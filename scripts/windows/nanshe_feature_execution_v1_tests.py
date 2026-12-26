"""Windows-only feature_execution v1 runner for W-FE-01 through W-FE-16.

Does not rerun R04-R07 campaigns. Does not treat a missing historical hook as
behavioural RED. Parser and SHA-256 oracles are independent of the C++ formatter.
"""
from __future__ import annotations

import argparse
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SCRIPT_DIR = Path(__file__).resolve().parent
FIXTURE_DIR = SCRIPT_DIR / "fixtures" / "nanshe_feature_execution_v1"
VSDEVCMD = Path(r"C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\VsDevCmd.bat")
GREEN = "[NANSHE] GREEN: Windows CTests completed; runtime and integration acceptance reported separately."
CASE_IDS = [f"W-FE-{i:02d}" for i in range(1, 17)]
FIELDS = [
    "v",
    "source_commit",
    "source_reason",
    "pid",
    "process_start_100ns",
    "worker_instance",
    "ticket",
    "seq",
    "origin",
    "result_kind",
    "outcome",
    "stop",
    "check",
    "backend",
    "cancel_recorded",
    "history_committed",
    "intent",
    "budget",
    "candidate_total_tokens",
    "candidate_deadline_ms",
    "pipe_client_ms",
    "client_body_cap",
    "store_cap",
    "applied_total_tokens",
    "applied_deadline_ms",
    "applied_body_cap",
    "input_tokens",
    "prefill_tokens",
    "sampled",
    "accepted",
    "emitted",
    "context_tokens",
    "slices",
    "bicp_est_tokens",
    "composition",
    "marked",
    "body_bytes",
    "body_sha256",
    "payload_bytes",
    "payload_sha256",
    "transport_receipt",
]
PREFIX = "[Nanshe] feature_execution "
STREAM_CAP = 64 * 1024
NORMAL_TIMEOUT = 15
PIPE_TIMEOUT = 30


def fail(message: str) -> None:
    print("FAIL " + message)
    raise SystemExit(1)


def sha256_hex(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def parse_fe_line(raw: bytes) -> dict[str, str] | None:
    if raw.endswith(b"\r\n"):
        body = raw[:-2]
    elif raw.endswith(b"\n"):
        body = raw[:-1]
    else:
        return None
    if len(body) > 1536 or not body.startswith(PREFIX.encode("ascii")):
        return None
    try:
        text = body.decode("ascii")
    except UnicodeDecodeError:
        return None
    parts = text.split(" ")
    if not parts or parts[0] != "[Nanshe]" or parts[1] != "feature_execution":
        return None
    pairs = parts[2:]
    if len(pairs) != len(FIELDS):
        return None
    parsed: dict[str, str] = {}
    for expected, pair in zip(FIELDS, pairs):
        if "=" not in pair:
            return None
        key, value = pair.split("=", 1)
        if key != expected or key in parsed or value == "":
            return None
        parsed[key] = value
    if parsed["v"] != "1":
        return None
    if parsed["applied_total_tokens"] != "unknown" or parsed["applied_deadline_ms"] != "unknown":
        return None
    if parsed["applied_body_cap"] != "unknown" or parsed["bicp_est_tokens"] != "unknown":
        return None
    if parsed["transport_receipt"] != "unknown":
        return None
    if parsed["composition"] == "error":
        if parsed["marked"] != "unknown" or parsed["body_sha256"] != "unknown" or parsed["payload_sha256"] != "unknown":
            return None
    return parsed


def collect_stream(pipe, bucket: bytearray, overflow: list[bool]) -> None:
    discarding = False
    pending = bytearray()
    while True:
        chunk = pipe.read(256)
        if not chunk:
            break
        if len(bucket) + len(chunk) > STREAM_CAP:
            overflow[0] = True
            bucket.extend(chunk[: max(0, STREAM_CAP - len(bucket))])
            continue
        bucket.extend(chunk)
        pending.extend(chunk)
        while True:
            nl = pending.find(b"\n")
            if nl < 0:
                if len(pending) > 1536:
                    discarding = True
                    pending.clear()
                break
            line = bytes(pending[: nl + 1])
            del pending[: nl + 1]
            if discarding:
                discarding = False
                continue
            if len(line.rstrip(b"\r\n")) > 1536:
                continue


def run_exe(exe: Path, case: str, env: dict[str, str], timeout: int) -> tuple[int, bytes, bytes]:
    merged = os.environ.copy()
    merged.update(env)
    proc = subprocess.Popen(
        [str(exe), "--self-test-feature-execution", case],
        cwd=str(ROOT),
        env=merged,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    stdout = bytearray()
    stderr = bytearray()
    overflow = [False]
    threads = [
        threading.Thread(target=collect_stream, args=(proc.stdout, stdout, overflow), daemon=True),
        threading.Thread(target=collect_stream, args=(proc.stderr, stderr, overflow), daemon=True),
    ]
    for thread in threads:
        thread.start()
    try:
        rc = proc.wait(timeout=timeout)
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.wait(timeout=5)
        fail(f"{case} timed out")
    for thread in threads:
        thread.join(timeout=5)
    if overflow[0]:
        fail(f"{case} exceeded capture cap")
    return rc, bytes(stdout), bytes(stderr)


def fe_lines(stderr: bytes) -> list[bytes]:
    lines = []
    for raw in stderr.splitlines(keepends=True):
        if raw.startswith(PREFIX.encode("ascii")):
            lines.append(raw)
    return lines


def completion_lines(stderr: bytes) -> list[bytes]:
    prefix = b"[Nanshe] nsh1-completion v=1 "
    return [raw for raw in stderr.splitlines(keepends=True) if raw.startswith(prefix)]


def require_pass(case: str, rc: int, stdout: bytes) -> None:
    if rc != 0 or f"PASS {case}".encode("ascii") not in stdout:
        sys.stdout.buffer.write(stdout)
        fail(f"{case} self-test rc={rc}")


def vs_cmd(inner: str) -> subprocess.CompletedProcess[str]:
    handle, raw = tempfile.mkstemp(prefix="nanshe-fe-", suffix=".cmd")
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
        return subprocess.run(["cmd", "/c", str(script)], cwd=str(ROOT), text=True, capture_output=True)
    finally:
        script.unlink(missing_ok=True)


def launcher(args: list[str], env: dict[str, str]) -> subprocess.CompletedProcess[str]:
    merged = os.environ.copy()
    merged.update(env)
    return subprocess.run(
        ["cmd", "/c", str(SCRIPT_DIR / "nanshe.bat"), *args],
        cwd=str(ROOT),
        env=merged,
        text=True,
        capture_output=True,
    )


def configure_scratch(scratch: Path, cmake_body: str) -> None:
    (scratch / "CMakeLists.txt").write_text(cmake_body, encoding="utf-8", newline="\n")
    cfg = vs_cmd(f'cmake -S "{scratch}" -B "{scratch}" -G Ninja -DCMAKE_BUILD_TYPE=Debug')
    if cfg.returncode != 0:
        print(cfg.stdout + cfg.stderr)
        fail("scratch configure")


def check_parser_negatives() -> None:
    good = (
        PREFIX
        + "v=1 source_commit=unknown source_reason=not-configured pid=1 process_start_100ns=1 "
        "worker_instance=1 ticket=1 seq=1 origin=typed-engine result_kind=typed outcome=completed "
        "stop=model-eog check=not-applicable backend=mock cancel_recorded=0 history_committed=1 "
        "intent=quick-chat budget=adaptive candidate_total_tokens=256 candidate_deadline_ms=60000 "
        "pipe_client_ms=240000 client_body_cap=16000 store_cap=16384 applied_total_tokens=unknown "
        "applied_deadline_ms=unknown applied_body_cap=unknown input_tokens=measured:8 "
        "prefill_tokens=measured:8 sampled=measured:3 accepted=measured:2 emitted=measured:2 "
        "context_tokens=measured:2048 slices=measured:1 bicp_est_tokens=unknown composition=frame "
        "marked=0 body_bytes=2 body_sha256=" + ("ab" * 32) + " payload_bytes=2 payload_sha256="
        + ("cd" * 32) + " transport_receipt=unknown\n"
    ).encode("ascii")
    if parse_fe_line(good) is None:
        fail("parser rejected canonical fixture")
    if parse_fe_line(good.replace(b"v=1", b"v=2", 1)) is not None:
        fail("parser accepted unsupported version")
    if parse_fe_line(good[:-1]) is not None:
        fail("parser accepted torn line")
    if parse_fe_line(good.replace(b"seq=1", b"seq=1 seq=1", 1)) is not None:
        fail("parser accepted duplicate key")
    oversize = PREFIX.encode("ascii") + (b"x" * 1600) + b"\n"
    if parse_fe_line(oversize) is not None:
        fail("parser accepted oversize")
    print("PASS parser_negative_oracles")


def check_launcher(build: Path) -> None:
    scratch_zero = Path(tempfile.mkdtemp(prefix="nanshe-fe-zero-"))
    scratch_fail = Path(tempfile.mkdtemp(prefix="nanshe-fe-fail-"))
    try:
        configure_scratch(
            scratch_zero,
            "cmake_minimum_required(VERSION 3.15)\nproject(nanshe_fe_zero NONE)\nenable_testing()\n",
        )
        logs = scratch_zero / "logs"
        logs.mkdir()
        zero = launcher(["tests"], {"NANSHE_BUILD": str(scratch_zero), "NANSHE_LOG_DIR": str(logs)})
        out = zero.stdout + zero.stderr
        if zero.returncode != 4 or GREEN in out:
            print(out)
            fail("W-FE-12 zero discovery")
        configure_scratch(
            scratch_fail,
            "cmake_minimum_required(VERSION 3.15)\n"
            "project(nanshe_fe_fail NONE)\n"
            "enable_testing()\n"
            "add_test(NAME nanshe.fe.intentional_fail COMMAND ${CMAKE_COMMAND} -E false)\n",
        )
        logs_fail = scratch_fail / "logs"
        logs_fail.mkdir()
        failed = launcher(["tests"], {"NANSHE_BUILD": str(scratch_fail), "NANSHE_LOG_DIR": str(logs_fail)})
        fout = failed.stdout + failed.stderr
        if failed.returncode != 1 or GREEN in fout:
            print(fout)
            fail("W-FE-12 failing registration")
        print("PASS W-FE-12 launcher controls")
    finally:
        shutil.rmtree(scratch_zero, ignore_errors=True)
        shutil.rmtree(scratch_fail, ignore_errors=True)
    discovered = subprocess.run(
        [
            "ctest",
            "--test-dir",
            str(build),
            "-N",
            "-R",
            r"^(nanshe.model_pipe.(cpu_profile_contract|gpu_policy_contract|synthetic_worker_contract|rooted_router_contract)|nanshe.response_ceiling.b02_record_field_order_stable)$",
        ],
        text=True,
        capture_output=True,
    )
    if discovered.returncode != 0 or "Total Tests: 5" not in discovered.stdout:
        print(discovered.stdout + discovered.stderr)
        fail("W-FE-12 named CTest discovery")
    print("PASS W-FE-12 named discovery")


def independent_digest_checks(exe: Path) -> None:
    rc, stdout, stderr = run_exe(exe, "W-FE-04", {"NANSHE_FEATURE_EXECUTION": "1"}, NORMAL_TIMEOUT)
    require_pass("W-FE-04", rc, stdout)
    lines = fe_lines(stderr)
    if len(lines) != 1:
        fail("W-FE-04 expected one FE line")
    parsed = parse_fe_line(lines[0])
    if parsed is None:
        fail("W-FE-04 parse")
    body = "café\r\n世界".encode("utf-8")
    if parsed["body_bytes"] != str(len(body)) or parsed["body_sha256"] != sha256_hex(body):
        fail("W-FE-04 independent body digest")
    if parsed["body_sha256"] == parsed["payload_sha256"]:
        fail("W-FE-04 body/payload digests must differ")
    if parsed["payload_bytes"] == parsed["body_bytes"]:
        fail("W-FE-04 payload includes marker/footer")
    print("PASS W-FE-04 independent digests")


def check_opt_in(exe: Path) -> None:
    rc_off, stdout_off, stderr_off = run_exe(exe, "W-FE-13-OFF", {}, NORMAL_TIMEOUT)
    require_pass("W-FE-13-OFF", rc_off, stdout_off)
    if fe_lines(stderr_off):
        fail("W-FE-13 unset emitted FE")
    if not completion_lines(stderr_off):
        fail("W-FE-13 unset missing legacy completion")
    rc_on, stdout_on, stderr_on = run_exe(exe, "W-FE-13", {"NANSHE_FEATURE_EXECUTION": "1"}, NORMAL_TIMEOUT)
    require_pass("W-FE-13", rc_on, stdout_on)
    on_lines = fe_lines(stderr_on)
    if len(on_lines) != 1 or parse_fe_line(on_lines[0]) is None:
        fail("W-FE-13 opt-in record")
    if b"feature_execution" in stdout_on:
        fail("W-FE-13 stdout leaked FE")
    rc_other, stdout_other, stderr_other = run_exe(
        exe, "W-FE-13-OTHER", {"NANSHE_FEATURE_EXECUTION": "true"}, NORMAL_TIMEOUT
    )
    require_pass("W-FE-13-OTHER", rc_other, stdout_other)
    if fe_lines(stderr_other):
        fail("W-FE-13 other env value enabled FE")
    print("PASS W-FE-13 opt-in and absence")


def check_legacy_bytes(exe: Path) -> None:
    golden = (FIXTURE_DIR / "compat_b02_golden.record").read_bytes().strip()
    payload = (FIXTURE_DIR / "legacy_untyped_hello.payload").read_bytes().replace(b"\r\n", b"\n").strip()
    rc, stdout, stderr = run_exe(exe, "W-FE-08", {"NANSHE_FEATURE_EXECUTION": "1"}, NORMAL_TIMEOUT)
    require_pass("W-FE-08", rc, stdout)
    comps = completion_lines(stderr)
    if len(comps) != 1:
        fail("W-FE-08 expected one legacy completion")
    line = comps[0].rstrip(b"\r\n")
    if not line.startswith(b"[Nanshe] nsh1-completion v=1 "):
        fail("W-FE-08 legacy prefix")
    if b"feature_execution" in line:
        fail("W-FE-08 injected FE into legacy line")
    fes = fe_lines(stderr)
    if len(fes) != 1:
        fail("W-FE-08 expected FE after opt-in")
    stderr_text = stderr.replace(b"\r\n", b"\n")
    if stderr_text.find(comps[0].replace(b"\r\n", b"\n")) > stderr_text.find(fes[0].replace(b"\r\n", b"\n")):
        fail("W-FE-08 legacy line must precede FE line")
    if sha256_hex(payload) != sha256_hex(b"SYNTHETIC TEST ONLY: hello"):
        fail("W-FE-08 payload fixture")
    if not golden.startswith(b"nsh1-completion v=1 "):
        fail("W-FE-08 golden fixture")
    ctest = subprocess.run(
        [
            "ctest",
            "--test-dir",
            str(Path(os.environ["NANSHE_FE_BUILD"])),
            "--output-on-failure",
            "-R",
            r"^nanshe\.response_ceiling\.b02_record_field_order_stable$",
        ],
        text=True,
        capture_output=True,
    )
    if ctest.returncode != 0:
        print(ctest.stdout + ctest.stderr)
        fail("W-FE-08 golden CTest")
    print("PASS W-FE-08 legacy compatibility")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", required=True)
    parser.add_argument("--build", required=True)
    args = parser.parse_args()
    exe = Path(args.exe)
    build = Path(args.build)
    if not exe.is_file():
        fail(f"missing exe {exe}")
    os.environ["NANSHE_FE_BUILD"] = str(build)
    check_parser_negatives()
    seen: dict[str, int] = {case: 0 for case in CASE_IDS}
    for case in CASE_IDS:
        timeout = PIPE_TIMEOUT if case in {"W-FE-11", "W-FE-12"} else NORMAL_TIMEOUT
        if case == "W-FE-12":
            check_launcher(build)
            seen[case] += 1
            print("PASS W-FE-12")
            continue
        rc, stdout, stderr = run_exe(exe, case, {"NANSHE_FEATURE_EXECUTION": "1"}, timeout)
        require_pass(case, rc, stdout)
        if b"feature_execution" in stdout:
            fail(f"{case} stdout contains feature_execution")
        lines = fe_lines(stderr)
        if not lines:
            sys.stderr.buffer.write(stderr)
            fail(f"{case} missing FE lines")
        for line in lines:
            if parse_fe_line(line) is None:
                fail(f"{case} FE parse")
        seen[case] += 1
        print(f"PASS {case} runner")
    independent_digest_checks(exe)
    check_opt_in(exe)
    check_legacy_bytes(exe)
    missing = [case for case, count in seen.items() if count != 1]
    extra = [case for case in seen if case not in CASE_IDS]
    if missing or extra or len(seen) != 16:
        fail(f"case accounting missing={missing} extra={extra}")
    print("GREEN nanshe_feature_execution_v1_tests 16/16")
    return 0


if __name__ == "__main__":
    sys.exit(main())
