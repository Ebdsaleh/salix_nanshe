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
at most 16,384 bytes of validated UTF-8, with source line references.
Grounding selects at most two matching line excerpts and rejects missing,
unsafe or over-budget evidence before loading the model.

GitHub: fixed HTTPS origin raw.githubusercontent.com, public repositories
only, explicit owner, repository, 40-character hexadecimal commit SHA
and conservative ASCII relative path. No credential forwarding,
redirect, private GitHub support, implicit branch resolution, or
repository writes. Fetch capped at 16,384 bytes with finite WinHTTP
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
