"""One local Granite process; five real conversation and retrieval requests.

Runs only on explicit operator command, no daemon or timed polling.
Input text is PUBLIC synthetic; output and machine paths remain PRIVATE.
The timeout kills a stuck child, it does not cancel llama decode cooperatively.
"""
from __future__ import annotations
import pathlib
import tempfile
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

# Focused one-turn probe isolates repository-grounded generation from the
# longer five-turn session and keeps separate source-vs-answer verdicts.
REPO_PROMPTS = (
    "/repo InferenceWorker::InferenceWorker|Which C++ file defines the inference worker constructor?",
    "/exit",
)
REPO_EXPLAIN_PROMPTS = (
    "/repo InferenceWorker::InferenceWorker|Which members does the constructor initialise in the shown C++ source?",
    "/exit",
)


def offline_watchdog_self_test() -> int:
    """Prove raw transcript survives termination without a real GGUF."""
    child_script = (
        "import sys,time\n"
        "sys.stdout.write('[Nanshe] CHAT_PHASE mode=repo "
        "state=inference-start\\n')\n"
        "sys.stdout.flush()\n"
        "time.sleep(10)\n"
    )
    try:
        with tempfile.TemporaryDirectory(prefix="nanshe_watchdog_") as temp:
            root = pathlib.Path(temp)
            transcript = root / "partial_stdout.txt"
            diagnostics = root / "diagnostics.txt"
            timed_out = False
            with transcript.open("xb") as output, diagnostics.open("xb") as errors:
                with subprocess.Popen(
                    [sys.executable, "-u", "-c", child_script],
                    stdin=subprocess.DEVNULL, stdout=output,
                    stderr=errors, shell=False,
                ) as process:
                    try:
                        process.communicate(timeout=2)
                    except subprocess.TimeoutExpired:
                        timed_out = True
                        process.kill()
                        process.communicate()
            preserved = transcript.read_text(encoding="utf-8")
            if (not timed_out or
                "[Nanshe] CHAT_PHASE mode=repo state=inference-start"
                    not in preserved or
                not diagnostics.is_file()):
                print("RED: timed-out child partial stdout was not retained.")
                return 1
    except OSError as error:
        print("RED: supervisor self-test: " + type(error).__name__)
        return 1
    print("PASS: supervised watchdog preserves flushed partial stdout")
    return 0

def main() -> int:
    if len(sys.argv) == 2 and sys.argv[1] == "--self-test-watchdog":
        return offline_watchdog_self_test()
    focus_repo = len(sys.argv) == 6 and sys.argv[5] == "--repo-only"
    focus_explain = len(sys.argv) == 6 and sys.argv[5] == "--explain-only"
    if len(sys.argv) != 5 and not focus_repo and not focus_explain:
        print("Usage: chat_tools_probe.py CONVERSATION_EXE GGUF ROOT "
              "DIAGNOSTICS [--repo-only|--explain-only]", file=sys.stderr)
        return 2
    exe, gguf, root, diagnostics = map(pathlib.Path, sys.argv[1:5])
    if not exe.is_file() or not gguf.is_file() or not root.is_dir():
        print("[Nanshe] Required executable, trusted GGUF or allowed root missing.",
              file=sys.stderr)
        return 2
    if diagnostics.exists() or not diagnostics.parent.is_dir():
        print("[Nanshe] Immutable diagnostics destination collision.",
              file=sys.stderr)
        return 2
    requested_prompts = (REPO_EXPLAIN_PROMPTS if focus_explain else
                         REPO_PROMPTS if focus_repo else PROMPTS)
    watchdog = 210 if (focus_repo or focus_explain) else 480
    conversation = ("\n".join(requested_prompts) + "\n").encode("utf-8")
    raw_path = diagnostics.parent / "chat_tools_child_stdout.txt"
    if raw_path.exists():
        print("[Nanshe] RED: immutable child stdout destination collision.",
              file=sys.stderr)
        return 2
    timed_out = False
    return_code = 5
    # The child writes directly to a PRIVATE, run-specific file, not to a
    # pipe whose buffered output is discarded if the watchdog must kill it.
    # C++ emits/flushes phase and completion markers before each new turn.
    try:
        with diagnostics.open("xb") as stderr, raw_path.open("xb") as raw_out:
            with subprocess.Popen(
                [str(exe), "--chat-tools", str(gguf), str(root)],
                stdin=subprocess.PIPE, stdout=raw_out, stderr=stderr,
                shell=False,
            ) as child:
                try:
                    child.communicate(input=conversation, timeout=watchdog)
                except subprocess.TimeoutExpired:
                    timed_out = True
                    child.kill()
                    child.communicate()
                return_code = child.returncode
    except OSError as error:
        print("[Nanshe] RED: cannot launch local model process: "
              + type(error).__name__, file=sys.stderr)
        return 5
    try:
        # A hard-killed process may leave a final partial UTF-8 scalar.
        # Preserve all preceding bytes for forensic progress analysis,
        # while completed sessions still require strictly valid UTF-8.
        text = raw_path.read_text(
            encoding="utf-8", errors="replace" if timed_out else "strict"
        )
    except (OSError, UnicodeError):
        print("[Nanshe] RED: unreadable or invalid model transcript.",
              file=sys.stderr)
        return 5
    print(text, end="", flush=True)
    if timed_out:
        phase = [line for line in text.splitlines()
                 if "CHAT_PHASE mode=" in line or "CHAT_RESULT mode=" in line]
        print(f"[Nanshe] RED: model child exceeded {watchdog}-second watchdog; "
              "preserving raw partial stdout and diagnostics.",
              file=sys.stderr)
        print("CHAT-TOOLS TIMEOUT observed_progress_markers="
              + str(len(phase)))
        for line in phase[-10:]:
            print("CHAT-TOOLS PROGRESS " + line.strip())
        return 5
    replies = text.count("Nanshe> ")
    verified = text.count("[Nanshe] Verified source data")
    expected_completed = (
        ["repo"] if (focus_repo or focus_explain) else ["chat", "local", "repo", "github", "web"]
    )
    # Associate each tool's evidence with its own completed response.
    # A citation from some *other* turn cannot satisfy a missing source.
    segments: dict[str, str] = {}
    actual_completed: list[str] = []
    buffer: list[str] = []
    start_marker = "[Nanshe] CHAT_RESULT mode="
    status_marker = " status="
    # Adaptive inference: CHAT_RESULT carries the truthful outcome, e.g. "status=completed"
    # or "status=partial stop=total-tokens". Only "completed" satisfies the gate; a partial
    # answer still closes its segment (so its evidence is not attributed to another turn)
    # and is reported explicitly.
    partial_results: list[str] = []
    for line in text.splitlines():
        if line.startswith(start_marker) and status_marker in line:
            mode, status = line[len(start_marker):].split(status_marker, 1)
            if status == "completed":
                actual_completed.append(mode)
            else:
                partial_results.append(f"{mode}:{status.replace(' ', ',')}")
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
    sources_present = (
        source_ok["repo"] if (focus_repo or focus_explain) else all(source_ok.values())
    )
    answers_present = all("Nanshe> " in segments.get(mode, "")
                          for mode in expected_completed)
    repo_answers = [
        line.split("Nanshe> ", 1)[1]
        for line in segments.get("repo", "").splitlines()
        if "Nanshe> " in line
    ]
    repo_semantic_hit = (
        any("queue_" in answer and "engine_" in answer
            for answer in repo_answers)
        if focus_explain else
        any("InferenceWorker.cpp" in answer for answer in repo_answers)
    )
    repo_has_context = (
        "LINE 12:" in segments.get("repo", "")
        if focus_explain else True
    )
    expected_count = len(expected_completed)
    expected_source_count = 1 if (focus_repo or focus_explain) else 4
    print(f"CHAT-TOOLS DEMO SUMMARY expected_replies={expected_count} "
          f"completed_replies={replies} "
          f"expected_sources={expected_source_count} "
          f"verified_sources={verified} "
          f"required_sources_present={'yes' if sources_present else 'no'}")
    print("CHAT-TOOLS COMPLETIONS expected=" + ",".join(expected_completed)
          + " observed=" + ",".join(actual_completed))
    print("CHAT-TOOLS NOT-COMPLETED " + (" ".join(partial_results) if partial_results else "none"))
    print("CHAT-TOOLS SOURCE-BY-MODE " + " ".join(
        f"{mode}={'yes' if source_ok[mode] else 'no'}"
        for mode in expected_sources))
    if focus_explain:
        print("REPO EXPLANATION QUALITY expected=queue_,engine_ "
              f"initializer_names_present={'yes' if repo_semantic_hit else 'no'} "
              f"implementation_context_present={'yes' if repo_has_context else 'no'}")
    else:
        print("REPO ANSWER QUALITY expected=InferenceWorker.cpp "
              f"filename_named={'yes' if repo_semantic_hit else 'no'} "
              "(separate from source integrity)")
    if (return_code != 0 or replies != expected_count or
            verified != expected_source_count or
            not sources_present or not answers_present or
            actual_completed != expected_completed or
            ((focus_repo or focus_explain) and not repo_semantic_hit) or
            (focus_explain and not repo_has_context)):
        print("[Nanshe] RED: real model or network path did not satisfy all gates.",
              file=sys.stderr)
        return 5
    print("[Nanshe] Foreground "
          + ("repo-explain" if focus_explain else
             "repo-only" if focus_repo else "five-turn")
          + " model+retrieval demonstration completed. "
          "Model factuality and citations require separate review.")
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
