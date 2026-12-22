"""Exact-source pin gate and read-only fixture byte diagnosis for ERIDU acceptance.

check ROOT SHA [--record FILE]
    PASS (exit 0) only when SHA is exactly 40 lowercase hex digits, ROOT's HEAD is that
    commit, and `git status` reports no tracked change and no untracked file. Anything else
    is RED (exit 4) and nothing is built. A remote branch that has moved on is reported, never
    pulled: a later commit needs its own pin.
diagnose ROOT [--record FILE]
    Read-only: for each tracked file under tests/fixtures/vccc, compares the blob id of the
    working-tree bytes (no filters) with the index blob, and reports line-ending attributes,
    core.autocrlf and `git ls-files --eol`. It changes nothing and recommends no cleanup.
--self-test
    Disposable git repositories only.

Never fetches, pulls, resets, checks out, cleans or writes inside ROOT. Git runs with
GIT_OPTIONAL_LOCKS=0 so even `git status` does not refresh the index file.
"""
from __future__ import annotations

import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

SHA_RE = re.compile(r"[0-9a-f]{40}")
FIXTURE_DIR = "tests/fixtures/vccc"
EXIT_PASS, EXIT_USAGE, EXIT_RED = 0, 2, 4


def git(root: Path, *args: str) -> tuple[int, str]:
    env = dict(os.environ)
    env["GIT_OPTIONAL_LOCKS"] = "0"
    env["GIT_TERMINAL_PROMPT"] = "0"
    try:
        done = subprocess.run(["git", "-C", str(root), *args], capture_output=True, env=env, timeout=120, check=False)
    except (OSError, subprocess.TimeoutExpired) as error:
        return 127, type(error).__name__
    return done.returncode, done.stdout.decode("utf-8", errors="replace")


def check(root: Path, pin: str) -> tuple[int, list[str]]:
    lines = [f"pinned-sha {pin}"]
    if not SHA_RE.fullmatch(pin):
        lines.append("RED: the pin must be exactly 40 lowercase hexadecimal digits; nothing was built")
        return EXIT_RED, lines
    rc, top = git(root, "rev-parse", "--show-toplevel")
    if rc != 0:
        lines.append("RED: not a git checkout; nothing was built")
        return EXIT_RED, lines
    rc, head = git(root, "rev-parse", "--verify", "HEAD^{commit}")
    head = head.strip()
    lines.append(f"head-sha {head or '-'}")
    rc_b, branch = git(root, "symbolic-ref", "--short", "-q", "HEAD")
    lines.append(f"branch {branch.strip() if rc_b == 0 and branch.strip() else '(detached)'}")
    rc_u, upstream = git(root, "rev-parse", "--verify", "-q", "@{upstream}")
    upstream = upstream.strip() if rc_u == 0 else ""
    lines.append(f"upstream-sha-known-locally {upstream or '-'} (not fetched)")
    rc_s, status = git(root, "status", "--porcelain=v1", "--untracked-files=all", "--ignore-submodules=none")
    entries = [s for s in status.splitlines() if s.strip()]
    failed = False
    if rc != 0 or head != pin:
        lines.append(f"RED: HEAD {head or '(unreadable)'} is not the pinned candidate {pin}; nothing was built."
                     " Reconcile and publish a new pin for a different commit.")
        failed = True
    if rc_s != 0:
        lines.append("RED: git status failed; nothing was built")
        failed = True
    elif entries:
        lines.append(f"RED: working tree is not clean ({len(entries)} entr{'y' if len(entries) == 1 else 'ies'}); nothing was built."
                     " Nothing was changed: decide yourself what to keep before re-running.")
        lines.extend("  " + e for e in entries[:40])
        if len(entries) > 40:
            lines.append(f"  ... {len(entries) - 40} more")
        failed = True
    if upstream and upstream != pin and not failed:
        lines.append("note: the upstream branch points elsewhere; this run tests the pinned commit only and does not pull")
    if not failed:
        lines.append("PASS: clean checkout at the exact pinned commit")
    return (EXIT_RED if failed else EXIT_PASS), lines


def diagnose(root: Path) -> tuple[int, list[str]]:
    lines = [f"fixture-diagnosis {FIXTURE_DIR} (read-only; nothing changed)"]
    _, autocrlf = git(root, "config", "--get", "core.autocrlf")
    _, eol = git(root, "config", "--get", "core.eol")
    lines.append(f"core.autocrlf {autocrlf.strip() or '(unset)'}; core.eol {eol.strip() or '(unset)'}")
    rc, staged = git(root, "ls-files", "-s", "--", FIXTURE_DIR)
    if rc != 0:
        lines.append("RED: cannot list fixtures")
        return EXIT_RED, lines
    rc_e, eols = git(root, "ls-files", "--eol", "--", FIXTURE_DIR)
    eol_by_path = {}
    for row in eols.splitlines():
        if "\t" in row:
            meta, path = row.split("\t", 1)
            eol_by_path[path] = " ".join(meta.split())
    differing = 0
    for row in staged.splitlines():
        if "\t" not in row:
            continue
        meta, path = row.split("\t", 1)
        index_blob = meta.split()[1]
        rc_h, raw = git(root, "hash-object", "--no-filters", "--", path)
        raw = raw.strip()
        if rc_h != 0:
            state = "MISSING-OR-UNREADABLE"
        elif raw == index_blob:
            state = "BYTE-EXACT"
        else:
            state = "BYTES-DIFFER"
        if state != "BYTE-EXACT":
            differing += 1
        _, attr = git(root, "check-attr", "text", "eol", "--", path)
        attrs = " ".join(a.split(": ", 1)[-1].replace(": ", "=") for a in attr.strip().splitlines()) if attr.strip() else "-"
        lines.append(f"{state} {path} eol[{eol_by_path.get(path, '-')}] attr[{attrs}]")
    lines.append(f"summary byte-exact={len(staged.splitlines()) - differing} differing={differing}")
    if differing:
        lines.append("RED: some fixture bytes differ from the committed blobs. Review them; this tool changes nothing.")
        return EXIT_RED, lines
    return EXIT_PASS, lines


def emit(lines: list[str], record: str | None) -> None:
    text = "".join(f"[NANSHE] {line}\n" for line in lines)
    sys.stdout.write(text)
    sys.stdout.flush()
    if record:
        with open(record, "a", encoding="utf-8", newline="\n") as handle:
            handle.write(text)


def self_test() -> int:
    if shutil.which("git") is None:
        print("[NANSHE] SKIP: git not available")
        return 0
    failures = []

    def expect(cond: bool, what: str) -> None:
        if not cond:
            failures.append(what)

    tmp = tempfile.mkdtemp(prefix="nanshe_pin_")
    try:
        _self_test_body(Path(tmp), expect)
    finally:
        # Git marks object files read-only on Windows; clear the bit before removing.
        def _writable(func, path, _exc):
            os.chmod(path, 0o700)
            func(path)
        if sys.version_info >= (3, 12):
            shutil.rmtree(tmp, onexc=_writable)
        else:
            shutil.rmtree(tmp, onerror=_writable)
    for f in failures:
        print(f"[NANSHE] FAIL: {f}")
    print(f"[NANSHE] {'GREEN' if not failures else 'RED'}: source pin self-test, {len(failures)} failure(s)")
    return 0 if not failures else 1


def _self_test_body(tmp: Path, expect) -> None:
    if True:
        repo = Path(tmp) / "repo"
        repo.mkdir()
        for args in (("init", "-q"), ("config", "user.email", "t@example.invalid"), ("config", "user.name", "t"),
                     ("config", "core.autocrlf", "false")):
            subprocess.run(["git", "-C", str(repo), *args], check=True)
        fx = repo / FIXTURE_DIR
        fx.mkdir(parents=True)
        (fx / ".gitattributes").write_bytes(b"* -text\n")
        (fx / "a.rcm").write_bytes(b"VCCC-RCM 1\nmanifest 1\n")
        subprocess.run(["git", "-C", str(repo), "add", "."], check=True)
        subprocess.run(["git", "-C", str(repo), "commit", "-q", "-m", "c1"], check=True)
        sha = subprocess.run(["git", "-C", str(repo), "rev-parse", "HEAD"], capture_output=True, check=True).stdout.decode().strip()

        rc, out = check(repo, sha)
        expect(rc == EXIT_PASS and any("PASS" in l for l in out), "exact clean pin passes")
        rc, out = check(repo, sha.upper())
        expect(rc == EXIT_RED, "upper-case pin refused")
        rc, out = check(repo, sha[:12])
        expect(rc == EXIT_RED, "abbreviated pin refused")
        rc, out = check(repo, "0" * 40)
        expect(rc == EXIT_RED and any("is not the pinned candidate" in l for l in out), "different commit refused")

        (repo / "README.txt").write_bytes(b"later\n")
        subprocess.run(["git", "-C", str(repo), "add", "README.txt"], check=True)
        subprocess.run(["git", "-C", str(repo), "commit", "-q", "-m", "c2"], check=True)
        rc, out = check(repo, sha)
        expect(rc == EXIT_RED, "a later commit is not the pinned candidate")
        subprocess.run(["git", "-C", str(repo), "checkout", "-q", sha], check=True)
        rc, out = check(repo, sha)
        expect(rc == EXIT_PASS and any("(detached)" in l for l in out), "detached exact pin passes")

        (repo / "scratch.txt").write_bytes(b"owner work\n")
        rc, out = check(repo, sha)
        expect(rc == EXIT_RED and any("?? scratch.txt" in l for l in out), "untracked file refused and listed")
        expect((repo / "scratch.txt").read_bytes() == b"owner work\n", "untracked file preserved")
        (repo / "scratch.txt").unlink()

        crlf = b"VCCC-RCM 1\r\nmanifest 1\r\n"
        (fx / "a.rcm").write_bytes(crlf)
        rc, out = check(repo, sha)
        expect(rc == EXIT_RED and any(" M " in l or "M tests" in l for l in out), "modified fixture refused")
        rc, out = diagnose(repo)
        expect(rc == EXIT_RED and any(l.startswith("BYTES-DIFFER tests/fixtures/vccc/a.rcm") for l in out), "CRLF fixture diagnosed")
        expect((fx / "a.rcm").read_bytes() == crlf, "diagnosis changes nothing")
        (fx / "a.rcm").write_bytes(b"VCCC-RCM 1\nmanifest 1\n")
        rc, out = diagnose(repo)
        expect(rc == EXIT_PASS and any("summary byte-exact=2 differing=0" in l for l in out), "byte-exact fixtures pass")
        rc, out = check(Path(tmp) / "nope", sha)
        expect(rc == EXIT_RED, "non-checkout refused")


def main(argv: list[str]) -> int:
    if argv == ["--self-test"]:
        return self_test()
    record = None
    if len(argv) >= 2 and argv[-2] == "--record":
        record = argv[-1]
        argv = argv[:-2]
    if len(argv) == 3 and argv[0] == "check":
        rc, lines = check(Path(argv[1]), argv[2])
    elif len(argv) == 2 and argv[0] == "diagnose":
        rc, lines = diagnose(Path(argv[1]))
    else:
        print("Usage: check ROOT SHA [--record FILE] | diagnose ROOT [--record FILE] | --self-test", file=sys.stderr)
        return EXIT_USAGE
    emit(lines, record)
    return rc


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
