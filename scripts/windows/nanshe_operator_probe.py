"""Windows chat-tools functional probe: staged reading, research requests, VCCC consignment.

    py -3 nanshe_operator_probe.py EXE NANSHE_ROOT EVIDENCE_DIR [--model GGUF]
    py -3 nanshe_operator_probe.py --self-test

One `nanshe-model-conversation --chat-tools MODEL ROOT CHECKPOINT_DIR` process, fed a fixed
synthetic conversation. ROOT and CHECKPOINT_DIR are new folders inside EVIDENCE_DIR: two
synthetic C++ files and a copy of the real captured VCCC exchange from
NANSHE_ROOT/tests/fixtures/vccc/exchange_dev_3c73867 (read, never modified). Nothing is
fetched; nothing in the fixture is followed or run.

Functional checks are deterministic markers printed by Nanshe itself (FUNCTIONAL PASS/FAIL).
Model answers are copied to operator_probe_answers.txt for human review: answer quality is
NOT graded here. The model defaults to the saved Granite profile (path not printed).
"""
from __future__ import annotations

import hashlib
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

EXCHANGE = "tests/fixtures/vccc/exchange_dev_3c73867"
MC = "17979547671-17979547677861"
WATCHDOG_SECONDS = 2400

MATH_CPP = "int add(int a, int b) {\n    return a + b;\n}\n"
MAIN_CPP = "int add(int a, int b);\n\nint main() {\n    return add(2, 3);\n}\n"

CONVERSATION = (
    "/ophelp",
    "/add math.cpp",
    "/add main.cpp",
    "/files",
    "/staged How does main use add, and what value does main return?",
    "/show S2 L3-L5",
    "/request new probe request for lichen notes",
    "/request add local notes.txt text/plain 4096",
    "/request issue",
    f"/consignment import vccc/consignment-{MC} vccc/request-{MC}.rcm",
    f"/consignment ack vccc/ack-{MC}.sdp1",
    "/consignments",
    "/staged How much did sample 4 grow, according to the field notes?",
    "In one sentence, what did your previous staged answer say about main?",
    "Explain in detail how photosynthesis works, step by step.",
    "/exit",
)

# (label, marker that must appear in the transcript)
CHECKS = (
    ("operator help is served by the shared session", "/consignment ack FILE"),
    ("local file admitted under the launch root", "[Nanshe] added [1] math.cpp (cxx, "),
    ("second local file admitted", "[Nanshe] added [2] main.cpp (cxx, "),
    ("staged task ran through the worker", "[Nanshe] stage 1 observe S1"),
    ("staged status reported", "[Nanshe] staged status: outcome="),
    ("staged exchange recorded once in the conversation", "[Nanshe] conversation: this question and a bounded excerpt"),
    ("exact lines shown for a citation check", "  L5| }"),
    ("manifest written to the private checkpoint folder", "[Nanshe] manifest written: "),
    ("captured VCCC request bound", f"[Nanshe] request bound from request-{MC}.rcm"),
    ("captured VCCC delivery admitted as partial", f"[Nanshe] consignment consignment-{MC}: partial"),
    ("instruction-like item held", "not admitted item 3"),
    ("VCCC acknowledgement bound", f"[Nanshe] VCCC acknowledgement ack-{MC}.sdp1: bound"),
    ("acknowledgement report digest matches the import", "report digest matches the delivery imported in this session"),
    ("consignment items listed", "item 1 local:notes.txt (text/plain"),
    ("staged reading over consignment items", "VCCC consignment 17979547671"),
    ("ordinary chat turn still completes afterwards", "[Nanshe] CHAT_RESULT mode=chat status="),
    # RESPONSE-DELIVERY-2X-M01: the long Explain turn is planned with the doubled grant. Whether
    # it completes or stops (and why) is recorded for review, not graded here.
    ("long explain turn planned with the doubled grant (one status line)", ("[Nanshe] CHAT_STATUS", "intent=explain", "total=768")),
)


def tree_digest(root: Path) -> str:
    h = hashlib.sha256()
    for p in sorted(root.rglob("*")):
        rel = p.relative_to(root).as_posix()
        h.update(rel.encode() + b"\0")
        if p.is_file():
            h.update(hashlib.sha256(p.read_bytes()).digest())
    return h.hexdigest()


def stage_root(nanshe_root: Path, run: Path) -> tuple[Path, Path]:
    source = nanshe_root / EXCHANGE
    if not (source / f"ack-{MC}.sdp1").is_file():
        raise FileNotFoundError("captured VCCC exchange fixture missing")
    root = run / "operator_probe_root"
    store = run / "operator_probe_checkpoint"
    root.mkdir()
    store.mkdir()
    (root / "math.cpp").write_bytes(MATH_CPP.encode())
    (root / "main.cpp").write_bytes(MAIN_CPP.encode())
    shutil.copytree(source, root / "vccc")
    return root, store


def present(text: str, marker) -> bool:
    """A string marker anywhere, or a tuple of markers that must share one line."""
    if isinstance(marker, str):
        return marker in text
    return any(all(m in line for m in marker) for line in text.splitlines())


def canned_line(marker) -> str:
    return marker if isinstance(marker, str) else " ".join(marker)


def evaluate(text: str, root_unchanged: bool, manifests: int, rc: int, timed_out: bool) -> tuple[bool, list[str]]:
    rows = []
    ok = True
    for label, marker in CHECKS:
        hit = present(text, marker)
        ok = ok and hit
        rows.append(f"FUNCTIONAL {'PASS' if hit else 'FAIL'} {label}")
    extra = (
        ("launch root unchanged by the session", root_unchanged),
        ("exactly one manifest file in the checkpoint folder", manifests == 1),
        ("process exited normally (no watchdog kill)", rc == 0 and not timed_out),
    )
    for label, hit in extra:
        ok = ok and hit
        rows.append(f"FUNCTIONAL {'PASS' if hit else 'FAIL'} {label}")
    return ok, rows


def answers(text: str) -> str:
    keep = []
    take = False
    for line in text.splitlines():
        if line.startswith("[Nanshe] staged answer") or line.startswith("Nanshe> "):
            take = True
        if line.startswith("[Nanshe] staged status:") or line.startswith("[Nanshe] CHAT_STATUS"):
            keep.append(line)
            keep.append("")
            take = False
            continue
        if take:
            keep.append(line)
    return "\n".join(keep) + "\n"


def run(exe: Path, model: Path, nanshe_root: Path, evidence: Path) -> int:
    root, store = stage_root(nanshe_root, evidence)
    before = tree_digest(root)
    raw = evidence / "operator_probe_child_stdout.txt"
    diag = evidence / "operator_probe_child_stderr.txt"
    conversation = ("\n".join(CONVERSATION) + "\n").encode("utf-8")
    timed_out = False
    with diag.open("xb") as err, raw.open("xb") as out:
        with subprocess.Popen([str(exe), "--chat-tools", str(model), str(root), str(store)],
                              stdin=subprocess.PIPE, stdout=out, stderr=err, shell=False) as child:
            try:
                child.communicate(input=conversation, timeout=WATCHDOG_SECONDS)
            except subprocess.TimeoutExpired:
                timed_out = True
                child.kill()
                child.communicate()
            rc = child.returncode
    text = raw.read_text(encoding="utf-8", errors="replace")
    manifests = len(list(store.glob("request-*.rcm")))
    ok, rows = evaluate(text, tree_digest(root) == before, manifests, rc, timed_out)
    (evidence / "operator_probe_answers.txt").write_text(
        "Model answers from the operator probe (NOT GRADED; review by a human).\n\n" + answers(text),
        encoding="utf-8", newline="\n")
    report = "\n".join(rows) + f"\nOPERATOR PROBE {'GREEN' if ok else 'RED'} exit={rc} timed_out={timed_out}\n"
    (evidence / "operator_probe_result.txt").write_text(report, encoding="utf-8", newline="\n")
    print(report, end="", flush=True)
    return 0 if ok else 1


def self_test() -> int:
    """Checker and staging logic on a canned transcript; no model, no Windows."""
    here = Path(__file__).resolve().parents[2]
    failures = []
    with tempfile.TemporaryDirectory() as tmp:
        run_dir = Path(tmp)
        try:
            root, store = stage_root(here, run_dir)
        except FileNotFoundError:
            print("[NANSHE] RED: fixture missing")
            return 1
        fixture_bytes = (here / EXCHANGE / f"ack-{MC}.sdp1").read_bytes()
        if (root / "vccc" / f"ack-{MC}.sdp1").read_bytes() != fixture_bytes:
            failures.append("fixture copied byte for byte")
        digest = tree_digest(root)
        canned = "\n".join(canned_line(marker) for _, marker in CHECKS) + "\n"
        ok, _ = evaluate(canned, True, 1, 0, False)
        if not ok:
            failures.append("all markers present passes")
        for drop in range(len(CHECKS)):
            partial = "\n".join(canned_line(m) for i, (_, m) in enumerate(CHECKS) if i != drop)
            if evaluate(partial, True, 1, 0, False)[0]:
                failures.append(f"missing marker {drop} must fail")
        if evaluate(canned, False, 1, 0, False)[0]:
            failures.append("changed root must fail")
        if evaluate(canned, True, 0, 0, False)[0] or evaluate(canned, True, 2, 0, False)[0]:
            failures.append("manifest count must be exactly one")
        if evaluate(canned, True, 1, 0, True)[0] or evaluate(canned, True, 1, 3, False)[0]:
            failures.append("timeout or bad exit must fail")
        (root / "new.txt").write_bytes(b"x")
        if tree_digest(root) == digest:
            failures.append("tree digest notices a new file")
        sample = "[Nanshe] staged answer (local model, 4 separate calls; NOT fact-verified):\nA [S1 L1].\n[Nanshe] staged status: outcome=completed\nNanshe> hi\n[Nanshe] CHAT_STATUS x\n"
        if "A [S1 L1]." not in answers(sample) or "Nanshe> hi" not in answers(sample):
            failures.append("answers extracted")
        split = "[Nanshe] CHAT_STATUS x intent=explain\nplan total=768\n"
        if present(split, CHECKS[-1][1]):
            failures.append("tuple markers must share one line")
        if len(CONVERSATION) < 10 or CONVERSATION[-1] != "/exit" or any(len(l.encode()) > 1024 for l in CONVERSATION):
            failures.append("conversation lines within the 1,024-byte chat-tools limit")
    for f in failures:
        print(f"[NANSHE] FAIL: {f}")
    print(f"[NANSHE] {'GREEN' if not failures else 'RED'}: operator probe self-test, {len(failures)} failure(s)")
    return 0 if not failures else 1


def main(argv: list[str]) -> int:
    if argv == ["--self-test"]:
        return self_test()
    model_arg = None
    if len(argv) == 5 and argv[3] == "--model":
        model_arg = argv[4]
        argv = argv[:3]
    if len(argv) != 3:
        print("Usage: EXE NANSHE_ROOT EVIDENCE_DIR [--model GGUF] | --self-test", file=sys.stderr)
        return 2
    exe, nanshe_root, evidence = map(Path, argv)
    if not exe.is_file() or not nanshe_root.is_dir() or not evidence.is_dir():
        print("[NANSHE] RED: operator probe NOT RUN: missing executable, source root or evidence folder", file=sys.stderr)
        return 2
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    try:
        import nanshe_model_profiles as profiles  # same folder; private path never printed
        import os
        model, origin = profiles.resolve("granite", model_arg, os.environ)
    except Exception as error:  # ConfigurationError and friends: fail closed, explain once
        print(f"[NANSHE] RED: operator probe NOT RUN: Granite model unavailable ({type(error).__name__}: {error})", file=sys.stderr)
        return 2
    print(f"[NANSHE] Operator probe: Granite from {origin} (path withheld); watchdog {WATCHDOG_SECONDS} s", flush=True)
    try:
        return run(exe, model, nanshe_root, evidence)
    except (OSError, FileNotFoundError) as error:
        print(f"[NANSHE] RED: operator probe could not run ({type(error).__name__})", file=sys.stderr)
        return 5


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
