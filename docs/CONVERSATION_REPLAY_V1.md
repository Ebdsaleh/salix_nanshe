# Nanshe private-input automated Granite chat replay v1

Date: 16 December 2026 (Australia/Brisbane).
Status: source candidate; ERIDU model-backed replay NOT YET executed.

## Purpose

Replay up to 30 real user prompts sequentially through ONE resident Granite
3.3 CPU model and the supervised InferenceWorker, without repeated loads.
This is a real GGUF functional exercise, not a mock, background agent,
network request or cloud inference. The replay uses the same recent-history
window as the interactive TALK console.

## Operator commands (VS2022 x64 Developer CMD)

First run the native CPU model gate, currently expected to register
117 CTests at this source candidate:

    call scripts\windows\nanshe.bat sync-model

After GREEN, keep original operator prompts OUTSIDE public source control.
Prepare a UTF-8 LF/CRLF file with one user message per line; 1–30 prompts,
1024 bytes per line and maximum file size 32 KiB. Optional final /exit
ends the replay without sending that word to the model.

    call scripts\windows\nanshe.bat model-conversation active_model --replay "C:\PRIVATE\prompts.txt"

A trusted explicit GGUF path can replace active_model. Input is never
executed as a shell command, a tool directive or a source-code instruction.
The tool never searches arbitrary local files for prompts. It prints each
submitted prompt/reply, fixed failure category, per-turn monotonic
milliseconds, and one total/completed/failed summary; exit code 5 means
at least one model/admission failure. Invalid files fail before model load.

No output file is written automatically. If you redirect stdout/stderr,
choose a PRIVATE path: the model backend can print local model paths
and metadata. Do not commit raw owner prompts or generation transcripts
to the public repository.

## Reliability and evidence scope

A no-model replay-parser CTest checks CRLF, /exit, oversized/empty/invalid
lines, embedded NUL, malformed UTF-8 and 31-turn rejection. Model-free
CTests cannot verify real inference, recall, correctness or reliability.

Owner evidence at c53eec4 showed 9 completed replies and 13 reported
generation failures across 22 submitted model prompts. The original
code rejected any less-than character in model output, including ordinary
C++ templates, and discarded error categories. The new source allows
literal angle brackets while blocking Granite special-token prefixes and
reports fixed, sanitized failure categories. These changes are
hypotheses/mitigations until the native model-backed replay is observed.

A completed result says only that one worker request returned text.
Actual quality, context recall and factual claims require a separate
rubric with expected markers and independent review. Only four recent
complete turn pairs are retained. No disk persistence, service, tools,
in-flight cancellation, hard generation timeout or VCCC integration.
A stalled active decode may still block the foreground process.

After source compiles and actual replay is recorded on the exact commit,
we can add owner-controlled expected markers and a quality rubric. Continue
read-only local files/GitHub and sourced web research independently under
the canonical owner directive; PR #1 stays draft and unmerged.


## Automatically archived private model replay

After a GREEN sync-model run at the current exact source revision,
run this one command from the existing VS2022 x64 Developer CMD:

    call scripts\windows\nanshe.bat replay-model active_model "%USERPROFILE%\Desktop\SalixNanshe_OwnerChat_Replay_PRIVATE_2026-12-16.txt"

This supervised model call reads an explicit private replay file and
reuses one resident CPU Granite worker for up to thirty turns. It records
model responses, sanitised failure reasons, and durations inside an
immutable unique-run-ID evidence ZIP and matching Desktop transcript.
No manual stdout redirection is needed. This is an actual model trial,
NOT a CTest. An outcome of PASS means zero failed model/admission calls,
not that the answers are correct, grounded or recall all prior context.

Original user prompts, model outputs, and local model paths can appear
in the evidence, which must remain PRIVATE and outside source Git.
No external services, agent execution or automatic model download.


## Self-contained synthetic 20-turn model smoke — no Desktop file required

Owner evidence from 16 December confirms the original private 22-prompt file
was absent from the assumed Desktop path, so the previous replay-model run
failed before loading Granite. That was a path/input-preflight failure, not
a GGUF decode failure. To avoid blocking the first functional gate on a
manual attachment download, Nanshe now includes a small, PUBLIC, synthetic
20-turn dialogue (with recent-word, number and project-codename recall
probes, and a C++ angle-bracket prompt). **No private owner text is embedded.**

After source build and CTests are native GREEN, run from VS2022 x64 CMD:

    call scripts\windows\nanshe.bat replay-model active_model --smoke

This loads the existing trusted local CPU Granite model ONCE and runs the
same worker, bounded history, per-turn timings, sanitised failure
categories and immutable private evidence packaging as replay-model.
The new no-model `nanshe.granite_conversation.smoke_fixture` CTest validates
that exactly 20 safe synthetic prompts fit the replay parser, without
loading a GGUF. Expected CPU CTest total after this source revision: **118**.
An actual GGUF smoke remains a SEPARATE owner-native gate and is NOT yet
verified. Completion counts never prove semantic accuracy. The original
22-prompt owner-private replay remains available later by explicitly
supplying its trusted file path; do not publish it in source control.


## 16 December 2026 — inference prompt byte-limit mismatch

Source review after accepted 118/118 native CTests at f9dd534 found a
real mismatch: `format_history()` allows up to 8192 formatted bytes,
but `Llama_Engine::predict_impl()` unconditionally rejected requests
above 2048 bytes. Longer conversations could therefore fail before
token-context budgeting, and the resulting generic backend-error category
masked the cause. The source candidate now uses an explicit tested
byte-bound selector: 8192 for Granite role-formatted prompts and
2048 for raw prompts. Independent llama.cpp context-token limit and
128-token generation reserve are unchanged. Two new model-free CTests
cover the exact boundaries. Expected CPU model suite: 120. Native
MSVC and real Granite 20-turn generation remain pending at this SHA;
a passing model-free fixture does NOT establish a real model fix.


## Optional, deliberately narrow recall rubric

The source candidate also scores six fixed probes within the public
synthetic 20-turn `--smoke` dialogue (turns 3, 5, 9, 11, 15, 18).
The check looks only for case-insensitive ASCII markers `cedar`,
`42`, or `lantern` in the corresponding model output. It records
matched, missed, or unavailable responses independently of the
completion/failure count. This is an **observable signal**, not
proof of understanding, factual correctness, or retained
history outside the four-complete-pair window. The rubric is
not applied to private owner inputs. A no-model
`nanshe.granite_conversation.recall_scoring` CTest covers the
deterministic markers and matching rules. CPU model suite is
expected to register **121 CTests** at this unverified source.


## Evidence separation after live 20-turn acceptance

The real CPU-only owner run at source `9623be4` completed **20/20**
model responses and scored **5/6** narrowly defined recall markers.
The single missed marker was the later Lantern probe; this is an
observed quality miss, not a generation failure. Total measured inference
elapsed time was 474,026 ms. A llama.cpp backend logging line
interleaved with an answer around turn 16 when stdout and stderr were
combined. The runner now keeps structured turn output in
`console_output.txt` and places backend stderr in a separate private
`model_backend_diagnostics.txt`, both included and SHA-256 checked in
an immutable per-run ZIP. This is a source candidate pending ERIDU
verification; the original combined raw evidence remains unchanged.
