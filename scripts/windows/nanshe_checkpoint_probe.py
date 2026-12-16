"""Explicit two-process real Granite save/resume demo.

A private session file is created only inside the unique owner evidence
directory. The C++ variable and value are synthetic; no personal prompts are embedded.
A process watchdog kills a stuck child, not cooperative decode cancellation.
"""
from __future__ import annotations
import hashlib
import pathlib
import subprocess
import sys

def invoke(args: list[str], prompts: str, diag, timeout: int) -> tuple[int, str]:
    with subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=diag, shell=False) as process:
        try:
            raw, _ = process.communicate(
                input=prompts.encode("utf-8"), timeout=timeout)
        except subprocess.TimeoutExpired:
            process.kill()
            process.communicate()
            raise TimeoutError("model decode exceeded child watchdog")
        return process.returncode, raw.decode("utf-8", errors="strict")

def main() -> int:
    if len(sys.argv) != 5:
        print("Usage: checkpoint_probe.py MODEL_EXE GGUF ROOT PRIVATE_RUN_DIR",
              file=sys.stderr)
        return 2
    exe, model, root, store = map(pathlib.Path, sys.argv[1:])
    if not exe.is_file() or not model.is_file() or not root.is_dir() or not store.is_dir():
        print("[Nanshe] RED: missing local executable/model/root/private run dir.",
              file=sys.stderr)
        return 2
    name = "recovery-demo"
    target = store / (name + ".nshc")
    diag_file = store / "model_backend_diagnostics.txt"
    if target.exists() or diag_file.exists():
        print("[Nanshe] RED: immutable private run destination collision.",
              file=sys.stderr)
        return 2
    try:
        with diag_file.open("xb") as diag:
            diag.write(b"=== checkpoint-save phase ===\n")
            diag.flush()
            first, first_text = invoke(
                [str(exe), "--chat-tools", str(model), str(root), str(store)],
                'In this fictional C++ unit test, the example is: '
                'constexpr const char* example_tag = "cedar"; '
                'What is the string value of example_tag? '
                'Answer with the value only.\n'
                "/save recovery-demo\n/exit\n",
                diag, 240)
            print("CHECKPOINT PHASE save\n" + first_text)
            initial = first_text.split("Nanshe> ", 1)
            initial_reply = initial[1].splitlines()[0].strip() if len(initial) == 2 else ""
            initial_confirmed = (
                "cedar" in initial_reply.lower()
                and "cannot" not in initial_reply.lower()
                and "don't" not in initial_reply.lower()
                and "do not" not in initial_reply.lower()
            )
            print("RECOVERY PHASE INITIAL VALUE confirmed="
                  + ("yes" if initial_confirmed else "no"))
            if (first != 0 or "CHAT_RESULT mode=chat status=completed" not in first_text
                or "Private checkpoint created (no overwrite)" not in first_text
                or not target.is_file() or not (11 <= target.stat().st_size <= 8192)):
                print("[Nanshe] RED: checkpoint save did not complete.",
                      file=sys.stderr)
                return 5
            digest_before = hashlib.sha256(target.read_bytes()).hexdigest()
            print("CHECKPOINT BYTES sha256=" + digest_before
                  + " bytes=" + str(target.stat().st_size))
            if not initial_confirmed:
                print("[Nanshe] RED: original GGUF did not acknowledge the "
                      "synthetic fact; cannot evaluate restart recall reliably.",
                      file=sys.stderr)
                return 5
            diag.write(b"=== checkpoint-resume phase ===\n")
            diag.flush()
            second, second_text = invoke(
                [str(exe), "--chat-tools", str(model), str(root), str(store),
                 "--resume", name],
                "In the C++ example from our previous exchange, "
                "what value was assigned to example_tag? "
                "Answer with the value only.\n/exit\n",
                diag, 240)
            print("CHECKPOINT PHASE resume\n" + second_text)
            if (second != 0 or "Checkpoint restored before worker start: 1 prior complete pairs" not in second_text
                or "CHAT_RESULT mode=chat status=completed" not in second_text):
                print("[Nanshe] RED: restored session did not run.",
                      file=sys.stderr)
                return 5
            if hashlib.sha256(target.read_bytes()).hexdigest() != digest_before:
                print("[Nanshe] RED: immutable checkpoint changed on resume.",
                      file=sys.stderr)
                return 5
            # Semantic recall after a genuine second GGUF load is a separate
            # test from the cryptographic byte equality and wire validity.
            answer = second_text.split("Nanshe> ", 1)
            recalled = len(answer) == 2 and "cedar" in answer[1].splitlines()[0].lower()
            print("RECOVERY SUMMARY saved_pairs=1 loaded_pairs=1 "
                  "resume_inference=completed initial_value_confirmed=yes "
                  "synthetic_value_recalled="
                  + ("yes" if recalled else "no"))
            if not recalled:
                print("[Nanshe] RED: resumed model did not recall synthetic C++ literal.",
                      file=sys.stderr)
                return 5
            return 0
    except (OSError, UnicodeError, TimeoutError) as error:
        print("[Nanshe] RED: checkpoint demonstration: " +
              type(error).__name__, file=sys.stderr)
        return 5

if __name__ == "__main__":
    raise SystemExit(main())
