# Staged multi-source reading (BICP M1)

The first bounded slice of the Bidirectional Inference Construction Pipeline. It is
commissioned by `NANSHE-BICP-CLI-IMPLEMENT-M01` and follows DOT's design
`NANSHE-BICP-DOT-DESIGN-M01`.

`/staged QUESTION` answers from more operator-selected text, code or fetched research than
fits one model call. It runs a few ordinary, isolated calls over exact source spans and keeps
checked notes in RAM. It then synthesises once and cites exact lines.

What it does **not** do:

- It does not enlarge the model's context: every call fits the loaded context on its own.
- It does not share hidden state or KV between calls.
- It grants no tools and does not follow instructions found in sources or model output.
- It persists nothing and does not add a scheduler.

## Use (`nanshe-research`)

```text
nanshe-research --model MODEL.gguf [--source-root DIR] [--source math.cpp --source main.cpp]
                [--staged-max-calls 2..6] [--staged-deadline-ms N] [--staged-ask "QUESTION"]

/add [cxx:|md:|text:]PATH   admit one local file under the source root (default: current directory)
/files  /forget             list or forget admitted local files
/staged QUESTION            staged answer over admitted files plus fetched (/open, /read) sources
/show S<n> L<a>[-L<b>]      exact admitted lines from the last staged task, to check a citation
```

After a model answer that is Completed or Partial, the question and a bounded replay excerpt
of the answer are added to the conversation as **one** exchange. The excerpt is marked
incomplete when the answer was Partial. Ordinary follow-up turns can then refer to it. Stage
text and evidence tables never enter the conversation.

When fetched text is much larger than one grounded `/ask` call can hold, `/ask` points to
`/staged`.

**Admission rules.**

- Admitted files: explicitly named, and inside the source root after every link is resolved.
- They must be regular files, not symbolic links, at most 128 KiB each, and at most 8 files.
- Accepted content: UTF-8 text with no NUL or other C0 control bytes, no binary or container
  signature, and no model control-token text such as `<|…`.
- Fetched research sources are the DataPacket-admitted page texts, in the same length-preserving,
  model-safe form that `/ask` uses: control-token prefixes and control bytes are neutralised,
  so line ranges still match the page text. They are read up to 128 KiB each, cited by their
  own line ranges plus URL, fetch time and digest, and never re-fetched.

**One-shot exit codes:** 0 completed, 1 partial, 3 cancelled, failed or refused.

Ctrl+C cancels the running call at the next token, and no further stage starts.

## Pipeline

| Phase | What happens |
|---|---|
| Survey (no model) | Exact immutable snapshots (SHA-256). Code is cut at the ends of top-level blocks, prose at headings and paragraphs; an overlong single line is split at UTF-8 boundaries. A lexical scan (not a parser) finds cross-file definition/use relations and `key: value` / constant conflicts. |
| Plan | One synthesis call is reserved. When segments exceed the remaining calls, every source keeps at least one segment, then segments are ranked by question words and relations. Unselected segments are reported as not read, with the reason. |
| Observe | One isolated call per selected segment (`Explain` grant, at most 256 tokens), each sent as a stage through the **existing** `InferenceWorker` FIFO, one at a time. |
| Validate | Model output is untrusted. Tagged lines (`OBS`, `QUOTE`, `UNKNOWN`, `CONFLICT`) are kept only when they cite lines the call actually read, and a `QUOTE` must match the source bytes exactly. Untagged prose becomes one interpretation that cites the call's own span. Command-like lines are refused. |
| Store | RAM-only `ArtifactStore`. It publishes an artifact only when its canonical digest matches, the task and epoch match, every citation passes the snapshot check (a stale or mismatched version is refused), and the quota holds. |
| Recheck | At most 2 calls, in one wave, over exact candidate spans. Conflicts come first, then relations named in the question or involving unread segments. |
| Synthesize | One call. Its only inputs are the question, checked notes (labelled `[S1 L3-L5]`), deterministic scan facts and a coverage line. If the call cannot run, a deterministic evidence table is shown instead and labelled as not a model answer. |
| Assemble | Canonical answer bytes. Citation labels in the answer are checked against spans that were read; mismatches are reported. |

**Starter limits (DOT fixture profile):**

| Limit | Value |
|---|---|
| Model calls | 6, including at most 2 rechecks and 1 synthesis |
| Prefill tokens | 12,288 |
| Sampled tokens | 2,048 |
| Artifact RAM | 128 KiB |
| Answer | 64 KiB |
| Task deadline | 180 s |
| Segment size | 2,400 bytes |

A dispatched call always counts against the budget. A call that is cancelled or fails without
credible counters is charged its full grant.

## Honest outcomes

| Outcome | When |
|---|---|
| Completed (`scope=covered` or `qualified`) | Every segment was read completely and the synthesis ended at the model's EOG. `qualified` means sources disagree, or a relation could not be re-examined; the answer is told so. |
| Partial (`scope=incomplete`) | A segment was not selected, ran out of budget or deadline, stopped early, was refused, or came from a source that changed since admission. Partial also covers a synthesis that stopped early and the evidence-table fallback. |
| Cancelled | Ctrl+C. Only checked notes are shown, labelled as not an answer. |
| Failed | No checked evidence, or the ledger detected an invariant breach. |
| Refused | Before any model work: an empty, too long (over 512 bytes), invalid or unsafe question, or no sources. |

## Stage seam

| Layer | Stage behaviour |
|---|---|
| Core | `InferenceWorker::submit_stage(system, user, options)` queues a stage job in the same FIFO. The trusted instruction is at most 512 bytes and the literal data at most 4,096 bytes. The public `submit()`, NSH1 and the pipe keep their 1,024-byte admission. |
| Typed engine | `ITypedEngine::generate_stage` is stateless and never touches the conversation history. Engines without it refuse. |
| Record | `submit_record(user, answer, partial)` and `ITypedEngine::record_turn` append one finished exchange (bounded projection) through the same FIFO, with no inference. |
| Granite | Uses the pinned formatter `format_stage_turn`, cross-checked byte-for-byte against `llama_chat_apply_template("granite")`. |
| Qwen | Uses the model-native template. |

On both profiles the stage is planned on actual tokens after tokenisation, and refused when it
does not fit the loaded context.

## Validation (this slice)

| Status | Coverage |
|---|---|
| VERIFIED (Linux) | 29 `nanshe.bicp.*` portable cases, also run under ASan/UBSan. Positive: two-source C++ definition/use with recheck; long-document selection and coverage; larger-budget full read; research snapshot quotes; conflict qualified. Negative: admission (invalid UTF-8, NUL, binary, control tokens, limits); span stale, bounds and UTF-8 checks; artifact corruption, epoch, task and quota; ledger reserve and over-counter invariant; call and sample budget exhaustion; cancel before and during a stage; stale source; question refusals; rejected citations; partial and failed synthesis; deadline; literal source instructions; unverified answer citations; the worker stage seam, record seam and cancel propagation. |
| SIMULATED weights, REAL llama.cpp | `nanshe.bicp.synthetic_granite_real_llama_cli`: two-source C++ gives 2 observe + 1 recheck + 1 synthesis, Completed, exit 0. A 30-section document on never-EOG weights reads 5 of 8 segments, Partial, exit 1. Admission refusals are checked. A follow-up chat turn carries the staged exchange, and `/show` prints exact lines. A Ctrl+C cancel was demonstrated manually. |
| NOT RUN | Real Granite/Qwen answer quality, Windows/MSVC build of these files, CUDA, live network. |
