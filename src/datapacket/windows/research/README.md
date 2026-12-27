# Windows DataPacket research pilot (M01/M02/M03)

Private Windows-owned, model-free text research slice. It is not a shipping command, not a live network client, and not PDF admission.

## What it does

1. Bind one conversation / operation / epoch.
2. Propose a trimmed query of at most 256 UTF-8 bytes. Show provider, query and next data exposure.
3. Require one unused operator consent. Consume that consent when search starts.
4. Search through the existing `ResearchSession` and `IReadingPort` reading lane.
5. Select a result only by stable index from the current search.
6. Read the selected URL through the attested DataPacket path.
7. Verify DPM1 decode, DPR1 bytes and SDP1 content hash. Publish a bounded quoted citation with distinct raw and excerpt SHA-256 values.

Typed outcomes: `offline`, `refusal`, `no-source`, `cancelled`, `citation-ready`. Rejected or held operations produce no citation.

## Build

From a VS2022 x64 Developer Command Prompt with Ninja:

```bat
cmake -S src/datapacket/windows/research -B <fresh-build> -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build <fresh-build> --target nanshe_windows_research_tests --parallel 2
ctest --test-dir <fresh-build> -R "^nanshe[.]win_research[.]m01_" --no-tests=error --output-on-failure
```

The standalone CMake adds the repository root as a subdirectory with runtime and llama OFF and `NANSHE_ENABLE_NET=ON`. It does not edit root or test CMake.

## Test adapter

`ResearchPilotTests.cpp` scripts DNS and hop transport in memory through `LiveReadingFetcher::set_factories_for_test`. That seam is test-only. The production composition never calls it. Fixtures under `tests/fixtures/` are inert HTML and JSON.

No live I/O, PDF/file admission, ERIDU run, merge or release is part of M01.

## M02 quarantine and scanner admission

`PrivateQuarantine` is the pilot-only `IQuarantineStore`. Shared `WindowsInspection` is not used. Staging is create-only under a caller-provisioned local fixed-volume root. Tokens are opaque. Readback uses the held file identity and exact hash. `InspectionBroker` scans those exact bytes with an injectable scanner. Clean, malicious, error, unavailable, timeout and cancel are typed. A clean scan never admits bytes; admission requires a later exact-hash operator decision.

```bat
cmake --build <fresh-build> --target nanshe_windows_quarantine_tests --parallel 2
ctest --test-dir <fresh-build> -R "^nanshe[.]win_research[.]m02_" --no-tests=error --output-on-failure
```

`FixtureScanner` and the quarantine test seams are test adapters, not shipping inputs. M02 does not parse PDF, run live HTTPS, or grant production admission.

## M03 isolated PDF broker

`PdfBroker` is a standalone research module. It reads quarantined bytes, requires attested `application/pdf` plus a `%PDF-` header, scans first, then requires exact-hash operator approval, then asks an injected sandbox gate and worker. A clean scan never launches a parser. Shared `WindowsInspection`, NSH2 and VCCC are not wired here.

Default builds keep `NANSHE_ENABLE_PDFIUM=OFF`. `PdfWorkerMain` then returns HELD. Named M03 tests use `FakePdfWorker` and `ProvenSandboxForTest`. The fake helper proves policy only and is not real-extraction evidence.

## B10/B11 operator PDF workspace (development/test)

`nanshe_windows_pdf_operator` is the operator-facing development entry point. It imports one or more local PDFs into a persistent workspace, lists and reopens documents, selects and inspects a document, searches across documents with document/page attribution, consumes selected documents through the untrusted PassiveText path, inspects chunks and provenance, and resumes interrupted workspace operations. Production PDF intake remains HELD. Default builds stay fail-closed unless `NANSHE_ENABLE_PDFIUM=ON` and `NANSHE_WIN_RESEARCH_PDF_EXTRACT=1`. Extracted text is untrusted. Inference/NSH2 is a separate boundary and is not invoked. A B10 single-document workspace that already has `session.txt` at the root remains readable.

```bat
set NANSHE_WIN_RESEARCH_PDF_EXTRACT=1
nanshe_windows_pdf_operator demo --workspace %TEMP%\nanshe-pdf-b11 --fixtures src\datapacket\windows\research\tests\fixtures
nanshe_windows_pdf_operator import --pdf src\datapacket\windows\research\tests\fixtures\willow_text.pdf --pdf src\datapacket\windows\research\tests\fixtures\mixed_hostile.pdf --workspace %TEMP%\nanshe-pdf-b11 --approve
nanshe_windows_pdf_operator list --workspace %TEMP%\nanshe-pdf-b11
nanshe_windows_pdf_operator open --workspace %TEMP%\nanshe-pdf-b11
nanshe_windows_pdf_operator select --workspace %TEMP%\nanshe-pdf-b11 --doc 1
nanshe_windows_pdf_operator inspect --workspace %TEMP%\nanshe-pdf-b11 --doc 1
nanshe_windows_pdf_operator search --workspace %TEMP%\nanshe-pdf-b11 --query Willow
nanshe_windows_pdf_operator consume --workspace %TEMP%\nanshe-pdf-b11 --doc 1
nanshe_windows_pdf_operator chunks --workspace %TEMP%\nanshe-pdf-b11 --doc 1
nanshe_windows_pdf_operator provenance --workspace %TEMP%\nanshe-pdf-b11 --doc 1
nanshe_windows_pdf_operator resume --workspace %TEMP%\nanshe-pdf-b11
```

## M01 extension framework (development/test)

`nanshe_windows_extension_host` is a trusted built-in registry. It lists, inspects, enables, disables and invokes installed extensions. Disabled extensions are refused. Enabled-state changes persist in `--state` and do not load or restart an inference model. The registry contains `pdf_workspace`, which reuses the B11 operator, and `local_notes`, a local add/list/search notebook. `status` prints `nanshe.extensions/1` for a future VCCC ON/OFF switch. No downloaded plugins and no network listener. Production PDF intake remains HELD.

```bat
set NANSHE_WIN_RESEARCH_PDF_EXTRACT=1
nanshe_windows_extension_host demo --state %TEMP%\nanshe-ext-m01 --workspace %TEMP%\nanshe-ext-m01-work --fixtures src\datapacket\windows\research\tests\fixtures
nanshe_windows_extension_host list --state %TEMP%\nanshe-ext-m01
nanshe_windows_extension_host invoke --state %TEMP%\nanshe-ext-m01 --id pdf_workspace -- demo --workspace %TEMP%\nanshe-ext-m01-pdf --fixtures src\datapacket\windows\research\tests\fixtures
nanshe_windows_extension_host invoke --state %TEMP%\nanshe-ext-m01 --id local_notes -- add --workspace %TEMP%\nanshe-ext-m01-notes --text "Willow research note"
nanshe_windows_extension_host disable --state %TEMP%\nanshe-ext-m01 --id local_notes
nanshe_windows_extension_host invoke --state %TEMP%\nanshe-ext-m01 --id local_notes -- list --workspace %TEMP%\nanshe-ext-m01-notes
nanshe_windows_extension_host enable --state %TEMP%\nanshe-ext-m01 --id local_notes
nanshe_windows_extension_host status --state %TEMP%\nanshe-ext-m01
```

## M02 Core-facing extension adapter

`nanshe.extensions/1` is documented in `src/extensions/ExtensionContract.md`. `nanshe_extension_adapter` is the callable Core bridge over the M01 registry. It does not replace the M01 host. OpenAI Core can include `src/extensions/ExtensionApi.h`. Claudia can register `online_research` through `register_extension`. Production PDF intake remains HELD.

```bat
nanshe_extension_adapter demo --state %TEMP%\nanshe-ext-m02 --workspace %TEMP%\nanshe-ext-m02-notes
nanshe_extension_adapter invoke --state %TEMP%\nanshe-ext-m02 --id local_notes --op add --workspace %TEMP%\nanshe-ext-m02-notes --text "Willow research note"
nanshe_extension_adapter disable --state %TEMP%\nanshe-ext-m02 --id local_notes
nanshe_extension_adapter status --state %TEMP%\nanshe-ext-m02
```

## M03 local file tools

`local_files` is a read-only built-in on the same `nanshe.extensions/1` registry. It lists, inspects, reads and searches files inside an explicitly authorised `--root`. Paths are canonicalised and confined. Traversal, file size and match counts are bounded. The extension does not execute files, invoke a shell, write source or scan arbitrary filesystem locations. File contents remain untrusted data.

```bat
nanshe_extension_adapter files-demo --state %TEMP%\nanshe-ext-m03 --workspace %TEMP%\nanshe-ext-m03-work
nanshe_extension_adapter invoke --state %TEMP%\nanshe-ext-m03 --id local_files --op list --root %TEMP%\nanshe-ext-m03-work
nanshe_extension_adapter invoke --state %TEMP%\nanshe-ext-m03 --id local_files --op read --root %TEMP%\nanshe-ext-m03-work --path src\widget.cpp --start 1 --end 20
nanshe_extension_adapter invoke --state %TEMP%\nanshe-ext-m03 --id local_files --op search --root %TEMP%\nanshe-ext-m03-work --query WillowInspect
nanshe_extension_adapter disable --state %TEMP%\nanshe-ext-m03 --id local_files
nanshe_extension_adapter enable --state %TEMP%\nanshe-ext-m03 --id local_files
```

## M04 project context

`project_context` is a read-only built-in on the same registry. It reuses `local_files` path confinement and bounded traversal to assemble a project overview and line-numbered source/documentation excerpts for a requested symbol or text. Matching is text search. Retrieved source remains untrusted evidence. Generated, binary and third-party trees such as `build`, `.git` and `vendor` are skipped.

```bat
nanshe_extension_adapter context-demo --state %TEMP%\nanshe-ext-m04 --workspace %TEMP%\nanshe-ext-m04-work
nanshe_extension_adapter invoke --state %TEMP%\nanshe-ext-m04 --id project_context --op overview --root %TEMP%\nanshe-ext-m04-work
nanshe_extension_adapter invoke --state %TEMP%\nanshe-ext-m04 --id project_context --op lookup --root %TEMP%\nanshe-ext-m04-work --query WillowInspect
nanshe_extension_adapter disable --state %TEMP%\nanshe-ext-m04 --id project_context
nanshe_extension_adapter enable --state %TEMP%\nanshe-ext-m04 --id project_context
```

## M05 Git workspace

`git_workspace` is a read-only built-in on the same registry. It inspects an explicitly authorised local Git repository and returns branch, HEAD, working-tree changes, recent commits and bounded diffs. Inspection uses a fixed allowlisted non-shell `git` invocation on Windows and Linux. The extension does not fetch, commit, checkout or accept user-supplied Git arguments. Diff text remains untrusted evidence.

```bat
nanshe_extension_adapter git-demo --state %TEMP%\nanshe-ext-m05 --workspace %TEMP%\nanshe-ext-m05-work
nanshe_extension_adapter invoke --state %TEMP%\nanshe-ext-m05 --id git_workspace --op status --root %TEMP%\nanshe-ext-m05-work
nanshe_extension_adapter invoke --state %TEMP%\nanshe-ext-m05 --id git_workspace --op log --root %TEMP%\nanshe-ext-m05-work
nanshe_extension_adapter invoke --state %TEMP%\nanshe-ext-m05 --id git_workspace --op show --root %TEMP%\nanshe-ext-m05-work --rev HEAD
nanshe_extension_adapter invoke --state %TEMP%\nanshe-ext-m05 --id git_workspace --op diff --root %TEMP%\nanshe-ext-m05-work --rev WORKTREE
nanshe_extension_adapter disable --state %TEMP%\nanshe-ext-m05 --id git_workspace
nanshe_extension_adapter enable --state %TEMP%\nanshe-ext-m05 --id git_workspace
```

## M06 build evidence

`build_evidence` is a read-only built-in on the same registry. It inspects existing CTest/JUnit XML and CMake/build logs inside an explicitly authorised workspace. It reports pass/fail/skip counts, failure excerpts and compiler diagnostics with source locations. The extension does not execute builds, tests or shells. XML and logs remain untrusted evidence. DTDs and external entities are refused.

```bat
nanshe_extension_adapter evidence-demo --state %TEMP%\nanshe-ext-m06 --workspace %TEMP%\nanshe-ext-m06-work
nanshe_extension_adapter invoke --state %TEMP%\nanshe-ext-m06 --id build_evidence --op discover --root %TEMP%\nanshe-ext-m06-work
nanshe_extension_adapter invoke --state %TEMP%\nanshe-ext-m06 --id build_evidence --op summary --root %TEMP%\nanshe-ext-m06-work
nanshe_extension_adapter invoke --state %TEMP%\nanshe-ext-m06 --id build_evidence --op failures --root %TEMP%\nanshe-ext-m06-work
nanshe_extension_adapter invoke --state %TEMP%\nanshe-ext-m06 --id build_evidence --op diagnostics --root %TEMP%\nanshe-ext-m06-work
nanshe_extension_adapter disable --state %TEMP%\nanshe-ext-m06 --id build_evidence
nanshe_extension_adapter enable --state %TEMP%\nanshe-ext-m06 --id build_evidence
```

## M07 evidence integrity

`evidence_integrity` is a read-only built-in on the same registry. It discovers evidence ZIPs and companion checksum, manifest and receipt files inside an explicitly authorised workspace. It stream-hashes archive bytes, compares declared SHA-256 sidecars, inspects ZIP structure, and reports claimed source identities without inventing provenance. The extension does not publish, upload, extract or modify packages. A matching checksum proves byte consistency only.

```bat
nanshe_extension_adapter integrity-demo --state %TEMP%\nanshe-ext-m07 --workspace %TEMP%\nanshe-ext-m07-work
nanshe_extension_adapter invoke --state %TEMP%\nanshe-ext-m07 --id evidence_integrity --op discover --root %TEMP%\nanshe-ext-m07-work
nanshe_extension_adapter invoke --state %TEMP%\nanshe-ext-m07 --id evidence_integrity --op verify --root %TEMP%\nanshe-ext-m07-work --path valid/pkg.zip
nanshe_extension_adapter invoke --state %TEMP%\nanshe-ext-m07 --id evidence_integrity --op receipt --root %TEMP%\nanshe-ext-m07-work --path valid/pkg.zip
nanshe_extension_adapter invoke --state %TEMP%\nanshe-ext-m07 --id evidence_integrity --op summary --root %TEMP%\nanshe-ext-m07-work --path valid/pkg.zip
nanshe_extension_adapter disable --state %TEMP%\nanshe-ext-m07 --id evidence_integrity
nanshe_extension_adapter enable --state %TEMP%\nanshe-ext-m07 --id evidence_integrity
```

## M08 portable Git backend

`git_workspace` keeps the same typed operations and payload lines on Windows and Linux. Repository discovery, authorised-root checks, branch and HEAD identification, working-tree status, bounded history, bounded diffs, detached HEAD, invalid revision and path refusal, and disable/re-enable all use the shared registry. Inspection remains strictly read-only. Core's temporary Linux Git shim must be retired by OpenAI after this backend lands; Grok does not edit Core files.

```bat
nanshe_extension_adapter git-demo --state %TEMP%\nanshe-ext-m08 --workspace %TEMP%\nanshe-ext-m08-work
nanshe_extension_adapter invoke --state %TEMP%\nanshe-ext-m08 --id git_workspace --op status --root %TEMP%\nanshe-ext-m08-work
nanshe_extension_adapter invoke --state %TEMP%\nanshe-ext-m08 --id git_workspace --op log --root %TEMP%\nanshe-ext-m08-work
nanshe_extension_adapter invoke --state %TEMP%\nanshe-ext-m08 --id git_workspace --op show --root %TEMP%\nanshe-ext-m08-work --rev HEAD
nanshe_extension_adapter invoke --state %TEMP%\nanshe-ext-m08 --id git_workspace --op diff --root %TEMP%\nanshe-ext-m08-work --rev WORKTREE
nanshe_extension_adapter disable --state %TEMP%\nanshe-ext-m08 --id git_workspace
nanshe_extension_adapter enable --state %TEMP%\nanshe-ext-m08 --id git_workspace
nanshe_extension_adapter git-security-demo --state %TEMP%\nanshe-ext-m08r1 --workspace %TEMP%\nanshe-ext-m08r1-work
nanshe_extension_adapter integrity-security-demo --state %TEMP%\nanshe-ext-m08r1 --workspace %TEMP%\nanshe-ext-m08r1-pkg
```

M08-R1 keeps inspection read-only and treats repositories as untrusted. User and system Git configuration are ignored. See `src/extensions/ExtensionContract.md` for the trust model and the legitimate workflows that change when global Git settings are not applied.

## PDFium real worker (opt-in)

`PdfiumExtract` is the real text adapter. It stays unlinked unless `NANSHE_ENABLE_PDFIUM=ON` and `NANSHE_PDFIUM_ROOT` points at the verified isolated pin. Runtime extraction also requires `NANSHE_WIN_RESEARCH_PDF_EXTRACT=1`. Default builds fail closed. Isolated test-only linking against the verified Windows x64 PDFium DLL is authorised. Production PDF intake stays off. See `PdfiumDependency.md`.

```bat
cmake --build <fresh-build> --target nanshe_windows_real_pdf_tests --parallel 2
ctest --test-dir <fresh-build> -R "^nanshe[.]win_research[.]pdfium_" --no-tests=error --output-on-failure
```

Fail-closed `pdfium_*` cases run without PDFium. They cover default-off, runtime opt-in without a linked library, unlinked extract, truncated/malformed helper input, fixture identity, exact-hash approval, in-process unlinked hold, cancel-before-launch, hash mismatch, scan hold, unavailable sandbox, missing package hash, path-escape and path-alias tokens, stale approval, concurrent extract refusal, idempotent replay, consumer refusal of incomplete outcomes, consume cancel, typed fake-worker crash, ordered multi-document batches, duplicate and stale packet rejection, acknowledgement cancel, batch backpressure, operator-visible batch status, queue cancel, replay-safe acknowledgements, out-of-order acknowledgement refusal, interrupted-batch restart, concurrent batch refusal, bounded retry, shutdown cancel, durable journal reconciliation, corrupted-journal refusal, uncheckpointed receipt recovery, completed-journal replay refusal, queue fairness, queue backpressure, admission cancel, journal resource exhaustion, inert handling of instruction-shaped PDF text, refusal of PDF-derived actions, reordered and duplicate journal receipts, stale-checkpoint recovery, truncated-tail repair, multi-batch catalog reconciliation, interrupted acknowledgement restart, queue starvation refusal and acknowledgement-boundary cancel. Real extraction cases are registered only when the verified toolchain is enabled. Those cases cover benign text, helper, broker and AppContainer process extraction, SDP1 handoff, bounded chunk consumption, DLL hash/path checks, DLL tamper refusal, JavaScript-inert handling, malformed, truncated, image-only, empty-text outcomes, page-limit, text-budget, oversized, cancel, process timeout, process crash, restart after crash, hang recovery, mixed-success batches, operator-visible real batch status, interrupted real-batch restart, concurrent real-batch refusal, durable real-journal restart, corrupted real-journal refusal, queued real-batch contention, untrusted authority-text and hostile-text extraction, real multi-batch journal reconciliation, real acknowledgement restart, real checkpoint-crash recovery and end-to-end extracted-text to SDP1 to consumer. Fake-worker M03 tests are not real-extraction evidence. Incomplete, truncated, empty, image-only and partial batch outcomes are never treated as full-document evidence. Instruction-shaped PDF text remains untrusted document content and never acquires executable authority. B09 adds source/chunk/receipt provenance binding, document-level inert citations, torn-journal recovery, catalog rebuild after crash, cross-batch replay refusal, double-acknowledgement replay safety, cancellation at the receipt boundary, concurrent restart refusal, and genuine forged-tool, forged-URL, forged-developer and mixed hostile fixtures.

```bat
cmake --build <fresh-build> --target nanshe_windows_pdf_tests --parallel 2
ctest --test-dir <fresh-build> -R "^nanshe[.]win_research[.]m03_" --no-tests=error --output-on-failure
```
