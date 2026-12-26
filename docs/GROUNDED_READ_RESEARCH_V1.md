# Salix-Nanshe: grounded TALK / READ / RESEARCH operator guide

Date: 2026-12-16 (Australia/Brisbane).
Canonical directive: private VirtualCompany/main docs/instructions/salix_nanshe.md, owner commit 3478d0a17.
Status: source candidate only; 126 CPU-model CTests expected. The last
owner-native accepted gate was **122/122 at ff6f0c4**. None of the
new grounding, network, or model-stdio source has run on ERIDU yet.

## Working feature entrypoints to validate on ERIDU

Run from the existing clean test checkout, VS2022 x64 Developer CMD.
All model-backed calls reuse the already configured trusted local GGUF
(`active_model`); they are explicit, foreground and create immutable
private run-ID archives. No GGUF download or hosted inference is required.

    call scripts\windows\nanshe.bat sync-model
    call scripts\windows\nanshe.bat ground-file active_model "%CD%" "README.md" "Granite" "Which local model is documented?"
    call scripts\windows\nanshe.bat github-file Ebdsaleh salix_nanshe ff6f0c4db9306a10547c32a6aec7e61405e5d0a1 README.md Granite
    call scripts\windows\nanshe.bat ground-github active_model Ebdsaleh salix_nanshe ff6f0c4db9306a10547c32a6aec7e61405e5d0a1 README.md Granite "Which model does this commit document?"
    call scripts\windows\nanshe.bat web-search "RAII"
    call scripts\windows\nanshe.bat ground-web active_model "RAII"

Each command is independent; on RED retain and upload its original run-ID
ZIP, checksum companion and matching console. No single all-or-nothing
chained command should conceal independent feature failures.

## Authority and bounded evidence

Local file: operator selects exact directory and relative path, with
Windows HANDLE final-path containment and reparse-point checks. It reads
at most 65,536 bytes of validated UTF-8, with source line references.
Grounding selects at most two matching line excerpts and rejects missing,
unsafe or over-budget evidence before loading the model.

GitHub: fixed HTTPS origin raw.githubusercontent.com, public repositories
only, explicit owner, repository, 40-character hexadecimal commit SHA
and conservative ASCII relative path. No credential forwarding,
redirect, private GitHub support, implicit branch resolution, or
repository writes. Fetch capped at 65,536 bytes with finite WinHTTP
timeouts. Output includes revision and canonical GitHub source URL;
grounding selects at most two numbered matching lines.

Web: fixed en.wikipedia.org Action API, explicit conservative ASCII
query (1–64 chars), one OpenSearch result and plain-text extract.
Two bounded HTTPS requests (32 KiB each) use finite timeouts, no
redirects or arbitrary URL selection. Canonical Wikipedia article URL
is rendered next to the extract. This is a first shallow *live*
research vertical, NOT general-purpose web browsing, reliable current
news lookup, arbitrary website fetching, or domain-independent search.
Unavailable/blocked/non-200 results return no source rather than a guess.

The model question must be <=160 UTF-8 bytes, retrieved source excerpt
<=700 bytes and complete prompt <=1024 bytes. The source is labelled
untrusted and cannot itself invoke tools or change permissions.
Actual generated replies are explicitly labelled *not fact-verified*;
verified excerpts and path/line or URL provenance are printed separately.
The model may still make inaccurate claims or omit an instructed citation.
Proof of sourced generation requires the actual owner-native GGUF run.

## Validation and safety

Existing 122 native CTests at ff6f0c4 are accepted separately from
the new candidate, which adds four model-free checks: grounded prompt
construction, GitHub path/excerpt parsing, Wikipedia JSON/search
parsing, and the NSH1 stdio frame fixture. Expected total: **126**.
Model-free CTests establish neither network availability nor real
GGUF answers. Native MSVC compilation plus each live run is required.

One CPU inference worker, 2048-token context, <=128 generated tokens
per request, bounded recent conversation history; no in-flight decode
cancellation, persistent memory, session journal, authenticated private
GitHub retrieval, general HTTPS fetch, or automatic agent dispatch.
Fetched text and model output are never trusted as host instructions.
Leave PR #1 draft/unmerged; Dot's independent audit remains separate.

## One resident Granite model for chat plus explicit file/GitHub/web commands

Interactive operator session, keeping the model loaded once:

    call scripts\windows\nanshe.bat chat-tools active_model "%CD%"

Type ordinary text, or use one explicit command:

    /file README.md|Granite|Which model is documented?
    /github Ebdsaleh|salix_nanshe|ff6f0c4db9306a10547c32a6aec7e61405e5d0a1|README.md|Granite|Which model is documented?
    /web RAII
    /exit

The root passed at launch is the only local filesystem allowlist.
Untrusted file, GitHub and web text never becomes a tool command.
GitHub requires a full pinned public commit SHA; web remains fixed-host
Wikipedia. All answers use the same resident bounded Granite worker.
Source citations are shown independently of the model's reply.

Automated one-process live demonstration:

    call scripts\windows\nanshe.bat chat-tools-demo active_model "%CD%"

This Python 3 supervisor submits a plain prompt, then local/GitHub/web
commands and /exit to one model process, validating four responses
and three source classes. It archives private run-ID stdout and stderr.
240-second process watchdog is a hard kill, not cooperative decode
cancellation. The new chat-tools mode is still unverified on ERIDU.

## Owner acceptance of the previous revision

The native Windows CPU model suite passed 126/126 at ec31e08 on
16 December 2026. Actual source-grounded Granite local/GitHub answers,
live Wikipedia RAII retrieval and model response, and three real model-
backed NSH1 response frames were demonstrated. A GitHub model answer
was unnecessarily hesitant; the Wikipedia excerpt cut mid-word.
The new source candidate now prefers complete excerpt sentences and
direct evidence-based phrasing. Native/real-model revalidation pending.

## 16 December 2026 — evidence packing regression (chat-tools demo RED)

Owner-native interactive demo at f2a6e906 passed 127/127 CTests but
returned only 3/4 expected model responses. The failed local README
command was rejected BEFORE inference: diagnostics reported code=5.
Two long 240-byte lines, provenance and the truncation marker exceeded
the 700-byte source limit. This was not a Granite context failure.

The source candidate keeps CLI read-file/find-file 240-byte display
unchanged but caps model-bound lines at 144 UTF-8-safe bytes, retaining
line numbers and relative path. The existing Windows local-read CTest
now runs actual HANDLE reads on two long matches plus a traversal
rejection. Native acceptance and four-turn rerun are pending.

## 16 December bounded scan-size headroom

Owner READ observations showed the main README reached 16,259 UTF-8
bytes, uncomfortably close to the earlier 16,384-byte whole-file
scan limit. The current candidate permits a single explicitly selected
local or public exact-commit GitHub text file up to **65,536 bytes**.
Root containment, path validation, HTTPS restrictions, UTF-8 checks,
the two-match grounded excerpt and the <=700-byte model evidence
remain unchanged. Scans larger than 65,536 bytes still fail closed.
The local native fixture now rejects a 65,537-byte file. Native
acceptance at this source is pending.

## One-root bounded repository discovery (developer candidate)

New native command after build:

    call scripts\windows\nanshe.bat repo-search "%CD%" "InferenceWorker"

Inside the same resident GGUF chat-tools console:

    /repo InferenceWorker|Where is the inference worker defined?

This explicitly requested scan traverses at most 96 directories
(depth <=5), visits at most 512 eligible source/doc files, and caps
each directory's entries at 2048 before declaring the search
incomplete. It skips reparse points and .git/vendor/out/build/cache
directories and reads candidate content using the existing real
Windows HANDLE-verifying file reader. Source scan is case-sensitive
literal ASCII, not semantic vector search or model-chosen tools.

The first valid matching file's two line-cited excerpts become one
grounded prompt <=1024 bytes; only <=700 retrieved bytes are sent
to Granite, with separate provenance in stdout. A scan that reaches
its cap without a usable match returns RED rather than inventing
completeness. READ and RESEARCH privilege boundaries are unchanged.

The updated chat-tools-demo now sends 5 requests in one process:
ordinary chat, explicit /file, /repo, /github and /web. It requires
all five per-mode completion markers and four grounded source results.
Total supervised child watchdog is 360s, still a kill rather than
cooperative in-flight decoder cancellation. Native expected CTests
are 128, including one new real-Windows repo search contract.
The new source and live five-turn demo are NOT YET native verified.

## Stronger actual repository discovery demonstration

The earlier five-turn owner-native PASS verified /repo dispatch but
searched for Granite, a term also present in the root README. The
updated live five-turn fixture searches for the exact C++ symbol
`InferenceWorker::InferenceWorker`, which is defined in
`src/core/InferenceWorker.cpp`. The functional gate now requires the
actual root-allowlisted cited source path and all four independent
completion modes (chat, local file, repo, GitHub and web = 5 turns).
That proves directory traversal reached a nested C++ file rather
than merely repeating a top-level README lookup. It remains a
deterministic literal search, not autonomous semantic code search.
Source candidate only; ERIDU validation pending.

## 16 December owner evidence and source-selection remediation

Owner-native source fd65c17: MSVC CPU-model build succeeded and all
**137/137 CTests passed** in run NANSHE-20261216-223713-59fd1964.
The five-turn real resident Granite demonstration in distinct run
NANSHE-20261216-223747-f823552f completed 5/5 model requests but
returned **RED** because `/repo InferenceWorker::InferenceWorker`
retrieved docs/GROUNDED_READ_RESEARCH_V1.md rather than the real
src/core/InferenceWorker.cpp constructor definition. Granite accurately
reported insufficient source evidence; this was a retrieval-selection
failure, not a model-call failure. Private checkpoint run
NANSHE-20261216-225108-fc7a7c0b passed save, restore and recalled
the synthetic C++ literal `cedar` across two real model processes.
ZIP CRC and same-run per-member SHA-256 checks passed; the binary
184-byte checkpoint has its own valid ledger SHA entry.

The source candidate now collects at most 512 candidate files beneath
the operator-approved root, scanning at most 96 folders, depth five,
and at most 2048 enumerated directory entries per directory. Search
prioritises eligible source-code extensions, particularly `src/`,
BEFORE following documentation as a fallback. A test deliberately
places a misleading documentation mention next to the real constructor
definition and asserts the correct source filename and line. A scan
that reaches capacity fails closed rather than silently claiming a
complete search. No extra filesystem authority was granted.

`/where InferenceWorker::InferenceWorker` is a new optional explicit
deterministic lookup that prints the source provenance without invoking
Granite; `/repo symbol|question` still asks the resident model to
answer from the selected source. The five-turn demonstration now
checks source evidence within each matched turn and reports answer
quality separately from tool provenance. No native source acceptance
is claimed for these post-fd65c17 changes.

## Qualified C++ symbol filename ranking

After accepted 138/138 native tests and a real /repo answer at
`7ecbc464`, source ranking now uses a conservative filename hint:
for qualified `Class::member`, prioritize `Class.cpp`/`Class.h` over
other code files containing a textual mention. It does not claim
semantic/AST verification. The real Windows CTest includes an
earlier-sorting `src/AAAReference.cpp` false-positive comment and
still requires the real `src/core/InferenceWorker.cpp` source.
This candidate requires a new native build and test gate.


## Contextual C/C++ source evidence — candidate (17 December 2026)

The previously accepted one-turn `/repo` answer located the constructor,
but supplied only its signature line to Granite. The new code-aware evidence
selection includes the first matched C/C++ line **plus three adjacent source
lines**, each with its original source line number. The code excerpt uses a
112-byte UTF-8-safe display cap per line and at most one match; document
search still returns two matched lines at 144 bytes. No new paths, tools,
filesystem permissions or network access are granted. The overall model
source-evidence limit stays **700 bytes**, with oversized data rejected.
The real Windows local-read contract now checks actual handle-backed
constructor context and rejects loss of source line citations. Native and
real-Granite explanatory QA remain pending at this source revision.
