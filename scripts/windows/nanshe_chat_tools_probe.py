"""One local Granite process; five real conversation and retrieval requests.

Runs only on explicit operator command, no daemon or timed polling.
Input text is PUBLIC synthetic; output and machine paths remain PRIVATE.
The timeout kills a stuck child, it does not cancel llama decode cooperatively.
"""
from __future__ import annotations
import pathlib
import subprocess
import sys

PROMPTS = (
    "Hello Nanshe. Give a one-sentence introduction.",
    "/file README.md|Granite|Which local model is documented?",
    "/repo InferenceWorker::InferenceWorker|Which C++ file defines the inference worker constructor?",
    "/github Ebdsaleh|salix_nanshe|ff6f0c4db9306a10547c32a6aec7e61405e5d0a1|README.md|Granite|Which local model is documented?",
    "/web RAII",
    "/exit",
)

def main() -> int:
    if len(sys.argv) != 5:
        print("Usage: chat_tools_probe.py CONVERSATION_EXE GGUF ROOT DIAGNOSTICS",
              file=sys.stderr)
        return 2
    exe, gguf, root, diagnostics = map(pathlib.Path, sys.argv[1:])
    if not exe.is_file() or not gguf.is_file() or not root.is_dir():
        print("[Nanshe] Required executable, trusted GGUF or allowed root missing.",
              file=sys.stderr)
        return 2
    if diagnostics.exists() or not diagnostics.parent.is_dir():
        print("[Nanshe] Immutable diagnostics destination collision.",
              file=sys.stderr)
        return 2
    conversation = ("\n".join(PROMPTS) + "\n").encode("utf-8")
    try:
        with diagnostics.open("xb") as stderr:
            with subprocess.Popen(
                [str(exe), "--chat-tools", str(gguf), str(root)],
                stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                stderr=stderr, shell=False,
            ) as child:
                try:
                    stdout, _ = child.communicate(input=conversation, timeout=360)
                except subprocess.TimeoutExpired:
                    child.kill()
                    child.communicate()
                    print("[Nanshe] RED: one-process interactive demo watchdog killed child.",
                          file=sys.stderr)
                    return 5
                result = child.returncode
    except OSError as error:
        print("[Nanshe] RED: cannot launch local model process: "
              + type(error).__name__, file=sys.stderr)
        return 5
    try:
        text = stdout.decode("utf-8", errors="strict")
    except UnicodeError:
        print("[Nanshe] RED: non-UTF8 model transcript.", file=sys.stderr)
        return 5
    print(text, end="")
    replies = text.count("Nanshe> ")
    verified = text.count("[Nanshe] Verified source data")
    actual_completed = [
        line.removeprefix("[Nanshe] CHAT_RESULT mode=").removesuffix(
            " status=completed")
        for line in text.splitlines()
        if line.startswith("[Nanshe] CHAT_RESULT mode=")
        and line.endswith(" status=completed")
    ]
    expected_completed = ["chat", "local", "repo", "github", "web"]

    sources_present = (
        text.count("NANSHE READ-ONLY SOURCE: README.md") >= 2
        and "NANSHE READ-ONLY SOURCE: src\\core\\InferenceWorker.cpp" in text
        and "NANSHE GITHUB SOURCE:" in text
        and "LIVE WEB SOURCE:" in text
    )
    print("CHAT-TOOLS DEMO SUMMARY expected_replies=5 completed_replies="
          f"{replies} expected_sources=3 verified_sources={verified} "
          f"all_three_source_classes={'yes' if sources_present else 'no'}")
    print("CHAT-TOOLS COMPLETIONS expected=" + ",".join(expected_completed)
          + " observed=" + ",".join(actual_completed))
    if (result != 0 or replies != 5 or verified != 4
            or not sources_present or actual_completed != expected_completed):
        print("[Nanshe] RED: real model or network path did not satisfy all gates.",
              file=sys.stderr)
        return 5
    print("[Nanshe] Foreground five-turn model+retrieval demonstration completed. "
          "Model factuality and citations require separate review.")
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
