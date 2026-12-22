# Nanshe adaptive inference v1: truthful completion, full answers, planner, governor, continuation

This implements DOT's corrected design `NANSHE-ADAPTIVE-DOT-DESIGN-M01`
(`test_82a9e30_Adaptive_Inference_Design_002.md`, completion contract and acceptance matrix) in
`salix_nanshe:test`. The design's pinned observations were revalidated against `b4a8261`: the
engine, worker and transport sources were byte-identical to DOT's pin. All numerical policy
below is DOT's **unvalidated candidate** starting values, not measured device behaviour.

## What changed

| Checkpoint | Implementation | Where |
|---|---|---|
| 01 Truthful completion | Typed `GenerationResult`: `StopReason` (model EOG, configured stop, internal step budget, total tokens, context, output bytes, deadline, cancelled, resource pressure, decode error, invalid output, unknown legacy, admission refused), `TurnOutcome` (completed / partial / refused / failed / cancelled), `StructureCheck`, counters (`prompt`, `sampled` ≥ `accepted` ≥ `emitted`, `slices`, `body_bytes`, withheld torn-UTF-8 bytes) and timings. The decode loop is the portable `GenerationTurn`, driven through an `ITokenBackend` port (the llama.cpp adapter is `LlamaTokenBackend`), so every branch is testable with a scripted backend. EOG and budget exhaustion are now different outcomes. | `src/core/GenerationOutcome.*`, `src/core/GenerationTurn.*`, `Llama_Engine::generate_formatted` |
| 01 Legacy compatibility | `predict_next_sequence`, `predict_granite_history` and `predict_qwen4_history` still return the historical strings. The legacy budget (`legacy_plan`) is exactly 128 tokens, with a refusal when prompt + 128 ≥ context, no continuation and no deadline. Chat-tools, the pipe and stdio keep their budget. | `Llama_Engine.cpp` |
| 01 Worker seam | Optional `ITypedEngine`. `InferenceWorker::Result` carries `has_typed`/`typed`; `Completed` keeps its legacy meaning (text delivered). New `cancel_active(id)` sets a cooperative flag that the engine observes at token boundaries. | `src/core/ITypedEngine.h`, `InferenceWorker.*` |
| 02 Full answer vs replay | `GraniteConversationEngine::generate` delivers the full body. History stores `replay_projection`, using the same `{4, 1024, 4096}` checkpoint format: an over-1,024-byte answer is kept as a marked excerpt (`[reply excerpted for context: first K of N bytes]`), a Partial answer is marked `[reply incomplete]`, and Cancelled/Failed/Refused turns are rolled back. **An over-1,024-byte answer is no longer discarded with `OutputTooLarge`** (this also applies to the legacy path). | `GraniteConversationEngine.*`, `replay_projection` |
| 03 Planner | `classify_intent`: a trusted hint or cheap keyword signals over the operator's own text. Retrieved text never raises the class. `plan_turn`: `A = min(runtime, training, policy context) − (actual tokens + guard 16)`. Candidate grants: QuickChat 64/128, Explain 128/384, Code 256/768, Analysis 192/640, Research 192/512. Total = min(grant, A, 1024, governor ceiling). Deadlines: 30/90/180 s, capped by the client deadline. Byte cap: min(65,536, client). Zero room is a Refused result; it never silently drops the user text. | `src/core/InferencePlanner.*` |
| 04 Governor | `CapSample` (unknown ≠ zero; staleness 2 s) is kept separate from `ResourcePolicy`. Rules: RAM reserve max(256 MiB, 20%); GPU reserve max(512 MiB, 25%); threads max(1, min(4, ⌈affinity/2⌉, ceiling)), or 1 when unknown; `admit_model_load` dry-runs before any load (`ModelDoesNotFit` / `ResourceUnknown`; memory-mapped weights give a warning); GPU layers are never raised above the approved `--gpu-layers`; strict refusal vs permitted CPU fallback when GPU headroom is below reserve; cooperative memory-pressure stop; a single-lease registry. Host adapters: Linux `/proc/meminfo` + `sched_getaffinity` (verified here), Windows `GlobalMemoryStatusEx` + affinity (not compiled here). | `src/core/ResourceGovernor.*` |
| 05 Same-turn continuation | `run_generation_turn` gives a first slice, then up to 2 slices of the **same** turn: the same KV, sampler and pending token, and no re-prompt. A continuation runs only after an internal step budget, when the last slice made progress (non-empty and not an exact repeat), and while total, context, deadline and byte room remain. The slice-boundary token is decoded exactly once. Exact appends only. The reason a continuation was declined is reported. | `src/core/GenerationTurn.*` |
| 06 Response-integrity interfaces | NSH1 v1 is unchanged. Staged **NSH2 v2.0** portable codec with: 24-byte header; Hello/Caps negotiation; Body ≤ 16 KiB × 15; 80-byte Final (outcome, stop, check, backend, counters, turn id, SHA-256); a transcript assembler that rejects count/digest/sequence/state/enum violations and reports a missing Final as delivery-incomplete. Plus `legacy_v1_delivery`: a bounded v1 payload that marks partial or over-limit answers and is never a silent fragment. **Not advertised on any endpoint; VCCC is untouched.** | `src/transport/FrameProtocolV2.*` |
| CLI | `nanshe-research` plans every turn automatically, prints the typed status and a plain-language PARTIAL/CANCELLED label, and runs the governor dry-run before load (`threads=1` on this 2-core host). Ctrl+C now also stops generation at the next token. Options: `--legacy-budget`, `--max-answer-bytes`, `--threads`, `--require-known-memory`, `--show-plan`. The evidence journal records the typed fields, never text (unless `--evidence-answers`). | `src/cli/NansheResearchMain.cpp` |

## Checkpoint 07: the NSH1 worker and every user-facing path

| Path | Budget | Truthful status | Notes |
|---|---|---|---|
| `InferenceWorker` (NSH1 worker) | `submit(prompt, SubmitOptions)` with `adaptive`, trusted `intent` (classified from the prompt only when none is given), `client_max_body_bytes`, `client_deadline_ms` and `pressure` | `Result::typed`, including `plan` and the exact `replay_text` | `cancel_active(id)` is cooperative; `submit(prompt)` is unchanged (legacy) |
| `nanshe-research` | Adaptive by default, through the worker; `--legacy-budget`, `--turn-deadline-ms` | Status line plus PARTIAL/CANCELLED label | Ctrl+C becomes `cancel_active`. Real-backend deadline and cancel are verified with synthetic weights. |
| chat-tools (Windows) | **Adaptive by default** for interactive turns. Intent comes from the operator's own line for chat, and is Research for `/file`, `/repo`, `/github` and `/web`, because composed prompts contain retrieved text. `NANSHE_BUDGET=legacy` disables it. | `CHAT_RESULT mode=… status=completed` only when Completed. Otherwise it prints `status=partial stop=…`, a `PARTIAL ANSWER` note and a `CHAT_STATUS` line. Grounded mode prints `GROUND STATUS`. The replay summary counts `partial=` separately. | The checkpoint mirror now stores the engine's `replay_text`, so an over-1,024-byte answer no longer disables saving (this fixes a regression from checkpoint 02). The replay/smoke and grounded launch modes keep the legacy budget. |
| NSH1 pipe for VCCC (Windows) | **Adaptive by default**, bounded to the **16,384-byte** v1 client store and a **240 s** turn deadline. VCCC's client waits 300 s for the response header (read-only check of VCCC `dev@4f885ad`, `nanshe_windows.cpp`). `NANSHE_BUDGET=legacy` disables it. | `compose_v1_reply`: Completed is delivered as-is. Partial or over-limit answers are marked inside the payload, and the verified-source footer is kept whole. Failures remain an Error frame. Each turn's typed status is logged to stderr (no text). | NSH1 v1 framing is unchanged |
| NSH1 stdio (Windows) | Legacy budget (unchanged) | Partial answers are marked through `compose_v1_reply`; the typed status is logged | — |
| `scripts/windows/nanshe_chat_tools_probe.py` | — | Parses the status token. Only `completed` satisfies the gate; other outcomes are listed as `CHAT-TOOLS NOT-COMPLETED`. | Segments still close on partial results |

## Checkpoint 08: complete answers within honest limits

| Change | Behaviour | Where |
|---|---|---|
| History no longer starves the answer | In adaptive mode, the engine plans every history window on real tokens, before any KV change. It runs the largest window whose plan reaches the intent's grant (Code 768). It leaves older complete exchanges out of **this turn's prompt only**: the newest user turn is always kept and stored history is unchanged. The result reports `context_pairs_omitted=N`. The CLI and chat-tools print a one-line note. Legacy budget behaviour is unchanged. | `Llama_Engine::prepare_formatted` / `run_prepared`, Granite and Qwen history loops |
| No false "structure not verified" | For a Code request, a prose answer (an explanation, a refusal) is `not-applicable`, so a model-EOG reply is Completed. Unfenced C-family code gets the same lexical check as a fenced block, and a fragment too short to judge stays `not-run`. C++14 digit separators (`1'000'000`) are no longer read as character literals. | `assess_structure` |
| Plan and status agree | A legacy-budget turn's plan line now names the turn's own intent and says `budget=legacy` (it used to read `intent=quick-chat` while the status said `intent=code`). The 128-token budget itself is unchanged. | `legacy_plan`, `describe_plan` |
| Replay excerpts stay well-formed | An excerpt that would end inside a code fence closes the fence before the `[reply excerpted …]` marker, and prefers a line boundary. It stays within the 1,024-byte replay limit. | `replay_projection` |
| NSH1 pipe budget | The answer budget is the 16,384-byte store minus the verified-source footer and a 192-byte marker reserve. A complete answer is therefore never cut just to fit; one that reaches the limit stops `output-bytes` and is marked. | `NansheModelPipeMain.cpp` |
| Plain conversation is adaptive | `nanshe.bat model-conversation` (the plain interactive console) is a real user path. Owner ERIDU evidence at `5c78424` shows it still used the fixed 128-token plan. It now uses the adaptive budget, typed status and Ctrl+C cancel, like chat-tools. Scripted replay/smoke and one-shot grounded modes keep the legacy budget. `NANSHE_BUDGET=legacy` is the rollback. | `NansheModelConversationMain.cpp` |
| Interactive Ctrl+C | In chat-tools and plain conversation, Ctrl+C during an answer cancels that answer at the next token boundary. The session and prior context continue. With no answer running, Ctrl+C keeps the default console behaviour. | `NansheModelConversationMain.cpp` |

## SDL2 cut-off diagnosis (deterministic fixture, `a12_sdl2_fixture_layer_trace`)

A complete 667-byte SDL2 C++ program, split into 167 tokens, was traced layer by layer:

- **Legacy 128-token budget:** stopped `total-tokens` after 128 tokens and 512 bytes. The
  structure check reports `incomplete`, because the cut lands inside the program. The legacy
  v1 delivery marks it ("response incomplete … stop=total-tokens") instead of a silent
  fragment.
- **Adaptive Code plan:** `completed`, `model-eog`, `lexical-passed`. The body is
  byte-identical to the fixture.
- **Staged v2 transcript:** the same bytes and the same SHA-256.

The historical 128-token budget can produce exactly a mid-program cut like `printf("SDL`. That
is not proof that it caused the owner's historical sample, which had no stage traces. On
ERIDU, running the same prompt through `nanshe-research --model … --show-plan` now prints the
real stop reason and counts. The VCCC store/render layers need the separate consumer ticket.

## Validation status

- **VERIFIED (Linux, GCC 13.3):**
  - `nanshe.adaptive.*` portable gate: 59 registered tests (A01, A02, A03, A04, A05 portable, A06/A07
    mocked, A08, A10, A11 lease, A12 fixture, checkpoint 07 worker rows, five new CP08 rows), plus the unchanged existing
    suites;
  - `-Werror` on the new libraries.
- **VERIFIED (owner ERIDU evidence, checkpoint 07 at `5c78424`):** Windows x64 Debug CPU MSVC
  build; 689 CTests, of which 687 passed and 2 are deferred skips.
- **SIMULATED weights, REAL llama.cpp:**
  - `nanshe.adaptive.synthetic_granite_real_llama_continuation` uses a never-EOG 7-token cycle
    GGUF;
  - legacy budget: `total-tokens`, 128 accepted, 1 slice;
  - adaptive Code plan: 3 same-turn slices, 768 accepted/emitted;
  - the 768 tokens stay in perfect cycle order (109 complete cycles), which proves KV
    continuity at slice boundaries;
  - a 3,730-byte answer was delivered in full with `history=committed-excerpt`;
  - CP08: after three long earlier exchanges, the Code turn still gets 768 tokens and reports
    `context_pairs_omitted`;
  - the existing `Hello synthetic` smoke is unchanged.
- **NOT RUN:**
  - real Granite/Qwen quality;
  - CUDA offload;
  - a Windows/MSVC build of the **checkpoint 08** changes (the Windows files were only
    syntax-checked against a minimal stub header on Linux);
  - ARM;
  - VCCC.
- **PENDING OWNER NATIVE:** ERIDU build plus a real-model SDL2 prompt with `--show-plan`.

## Not done here (by design or authorisation)

- The Windows integrations above (chat-tools, pipe, stdio) are **not compiled in the portable
  sandbox**. Checkpoint 07 built under MSVC on ERIDU. Checkpoint 08's Windows edits are PENDING
  OWNER NATIVE. `NANSHE_BUDGET=legacy` is the rollback.
- NSH2 v2 activation needs endpoint negotiation and the VCCC consumer. VCCC source is not
  modified; a separate ownership ticket is filed in VirtualCompany.
- Context and batch reconfiguration at idle, and calibration of the starting values.
- Configured stop sequences: the enum exists, but no configured stops are defined yet.
- Tokenizer-accurate packing of research excerpts is still byte-bounded (≤ 1,024-byte grounded
  prompt). The planner already uses the real formatted token count for budgets.
