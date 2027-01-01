"""Windows-only NSH1 functional runner for FN-01 through FN-12.

Model-free checks of complete, partial, cancel, error, recovery, bounded
deadline and multi-turn pipe delivery. Does not rerun R04-R08 campaigns.
"""
from __future__ import annotations

import argparse
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CASE_IDS = [f"FN-{i:02d}" for i in range(1, 13)]
TIMEOUTS = {
    "FN-09": 8,
    "FN-12": 20,
}


def fail(message: str) -> None:
    print("FAIL " + message)
    raise SystemExit(1)


def find_exe(explicit: str | None) -> Path:
    if explicit:
        path = Path(explicit)
        if path.is_file():
            return path
        fail("missing executable " + explicit)
    env = os.environ.get("NANSHE_MODEL_PIPE")
    if env and Path(env).is_file():
        return Path(env)
    fail("set NANSHE_MODEL_PIPE to nanshe-model-pipe.exe")
    raise AssertionError


def run_case(exe: Path, case: str) -> None:
    timeout = TIMEOUTS.get(case, 12)
    proc = subprocess.run(
        [str(exe), "--self-test-nsh1-functional", case, str(ROOT)],
        cwd=str(ROOT),
        capture_output=True,
        timeout=timeout,
        check=False,
    )
    stdout = proc.stdout.decode("utf-8", "replace")
    stderr = proc.stderr.decode("utf-8", "replace")
    sys.stdout.write(stdout)
    if proc.returncode != 0 or f"PASS {case}" not in stdout:
        sys.stderr.write(stderr)
        fail(f"{case} exit {proc.returncode}")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe")
    parser.add_argument("--case", action="append")
    args = parser.parse_args()
    exe = find_exe(args.exe)
    cases = args.case or CASE_IDS
    for case in cases:
        if case not in CASE_IDS:
            fail("unknown case " + case)
        run_case(exe, case)
        print("GREEN " + case)
    print(f"GREEN {len(cases)}/{len(cases)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
