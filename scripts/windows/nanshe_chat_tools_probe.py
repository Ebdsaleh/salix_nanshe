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
    expected_completed = ["chat", "local", "repo", "github", "web"]
    # Associate each tool's evidence with its own completed response.
    # A citation from some *other* turn cannot satisfy a missing source.
    segments: dict[str, str] = {}
    actual_completed: list[str] = []
    buffer: list[str] = []
    start_marker = "[Nanshe] CHAT_RESULT mode="
    end_marker = " status=completed"
    for line in text.splitlines():
        if line.startswith(start_marker) and line.endswith(end_marker):
            mode = line[len(start_marker):-len(end_marker)]
            actual_completed.append(mode)
            segments[mode] = "\n".join(buffer)
            buffer = []
        else:
            buffer.append(line)
    expected_sources = {
        "local": "NANSHE READ-ONLY SOURCE: README.md",
        "repo": "NANSHE READ-ONLY SOURCE: src\\core\\InferenceWorker.cpp",
        "github": "NANSHE GITHUB SOURCE:",
        "web": "LIVE WEB SOURCE:",
    }
    source_ok = {
        mode: (marker in segments.get(mode, "") and
               ("LINE " in segments.get(mode, "") if mode != "web"
                else "EXTRACT (untrusted; text only):" in segments.get(mode, "")))
        for mode, marker in expected_sources.items()
    }
    sources_present = all(source_ok.values())
    answers_present = all("Nanshe> " in segments.get(mode, "")
                          for mode in expected_completed)
    repo_answers = [
        line.split("Nanshe> ", 1)[1]
        for line in segments.get("repo", "").splitlines()
        if "Nanshe> " in line
    ]
    repo_semantic_hit = any("InferenceWorker.cpp" in answer
                            for answer in repo_answers)
    print("CHAT-TOOLS DEMO SUMMARY expected_replies=5 completed_replies="
          f"{replies} expected_sources=4 verified_sources={verified} "
          f"all_four_source_classes={'yes' if sources_present else 'no'}")
    print("CHAT-TOOLS COMPLETIONS expected=" + ",".join(expected_completed)
          + " observed=" + ",".join(actual_completed))
    print("CHAT-TOOLS SOURCE-BY-MODE " + " ".join(
        f"{mode}={'yes' if source_ok[mode] else 'no'}"
        for mode in expected_sources))
    print("REPO ANSWER QUALITY expected=InferenceWorker.cpp "
          f"filename_named={'yes' if repo_semantic_hit else 'no'} "
          "(separate from source integrity)")
    if (result != 0 or replies != 5 or verified != 4
            or not sources_present or not answers_present
            or actual_completed != expected_completed):
        print("[Nanshe] RED: real model or network path did not satisfy all gates.",
              file=sys.stderr)
        return 5
    print("[Nanshe] Foreground five-turn model+retrieval demonstration completed. "
          "Model factuality and citations require separate review.")
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
