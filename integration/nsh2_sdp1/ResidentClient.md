# Private resident client v1

For a human-operated session see [Interactive operator](Operator.md).

Experimental developer integration for VCCC. Start one trusted bridge per
conversation with private stdin/stdout pipes. Do not expose it on a network.
The bridge launches and authenticates its own service, with no global PID or
pipe discovery. It cannot attach to another operator's process. Keep the
bridge alive across requests. Run the [build steps](Resident.md) first.

From the checkout root, the following smoke commands create temporary synthetic
GGUFs, run the actual client, and need no owner weights or network.

Linux

```bash
python3 -B integration/nsh2_sdp1/resident_smoke.py build/chat/nanshe-packet
```

Windows x64 Developer Command Prompt with CHAT set per Resident.md

```bat
python -B integration\nsh2_sdp1\resident_smoke.py "%CHAT%\nanshe-packet.exe"
```

For the host application use the same trusted arguments as resident.py,
substituting resident_client.py. Pass an argument vector without a shell.
Use a trusted matching checkout, CPU executable and adjacent Windows DLL,
a private store, unique 32-hex key, granite or qwen4, local model and optional
last trusted --pin. Do not accept configuration from the message stream.
The desktop client owns conversation selection and its durable journal.

## Host protocol

Use UTF-8 JSON objects, one per LF line. Input limit 8192 bytes before LF,
queue depth 16. Use one writer. Drain stdout continuously and keep stderr
separate. Allow 128 KiB per output line. Never render text as executable
markup. EOF or oversize input closes the connection. Do not log private data.

Every event carries contract nanshe.resident-client/1, seq (increases from 1),
session (random epoch), state, event, request, ticket and correlation.
The last three may be null. Tickets, correlations and load_serial are decimal
strings for lossless 64-bit handling. The session is a routing guard, never
a credential. Trust rests on private inherited pipes and authenticated local
peer handles. This interface provides no encryption.

Wait for connecting and then ready. The service and resources probes must
agree on experimental mask 48 and CPU support. Ready additionally requires
authenticated bootstrap after model load. Inspect capabilities, remaining,
key, pid, pin and last. Negotiation is independently verified each turn.
Send the current session in every command. Exact fields are required.

| op | Additional fields | Effect |
|---|---|---|
| status | none | Snapshot of state, active identity and remaining capacity |
| submit | request, text | Increasing positive 31-bit integer and up to 1024 UTF-8 bytes |
| cancel | request, ticket | One Stop for the current accepted request |
| receipt | request, ticket, correlation, sha256 | Confirm locally staged delivery |
| recover | none | Explicit restart only from recoverable offline state |
| close | none | Cancel if active, then close |

Use one in-flight request. Observe negotiated, accepted and zero or more
preview deltas. Append only for matching identity. A rejected command leaves
the active request intact. A refusal can omit Accepted. stop_requested is
local intent. Only cancel_acks and the terminal outcome establish what won.

For delivery, verify the exact UTF-8 text digest, correlation, ticket and
80-byte Final (hex encoded per [service v1](service-v1.json)). Stage in the
client journal and automatically echo the matching receipt within four
seconds and the remaining NSH2 deadline. No interactive approval belongs here.
The bridge sends wire Ack only after matching delivery for completed output.
Noncompleted outcomes use settling and do not require a host receipt.
Late provisional events never replace a delivery. Use terminal text as
authoritative. Example exchange logic is executable in resident_smoke.py.

Terminal includes the validated Final, result (completed, partial, refused,
failed or cancelled), stop and diagnostic numbers, backend, cancel_sent,
cancel_acks, ack_sequence, acknowledged, settled, committed, pin and model
counters. Only promote a completed, committed turn after independent snapshot
readback. Keep the pin with the journal. The local plaintext snapshot is a
bounded inference cache of four pairs. No other outcome advances it.

A disconnected event invalidates the active stream. Missing terminal never
means success. If uncertain or held, reconcile the journal and trusted snapshot
before another launch. Do not guess a pin or replay a request. If recoverable,
recover creates a fresh session using the last verified pin. Keep request IDs
increasing. Idle yield, the [configured idle policy](ResidentPolicy.md), the ten-minute residence ceiling and the 16-turn limit can
require recovery. An initial startup failure exits the bridge. Treat unexpected
bridge EOF as unconfirmed, even if an earlier delivery was visible.

## VCCC coordination

Reviewed VirtualCompanyCommandCentre dev 2e897173f4152abd472f710680dca3ffa32723b8
windows_nsh2_transport.hpp, windows_nsh2_endpoint.hpp and windows_nsh2_panel.hpp.
The existing Port retires a process per exchange. This facade instead owns
exchange and retires each turn while retaining the worker. Adapt at the
application Result/Journal boundary. Do not pass JSON to Port::send or
start two wire controllers. VCCC maps progress, stages delivery, validates
the terminal, and decides display and journal policy. No VCCC code changed.
Deployment of experimental mask 0x30, preview and journal semantics awaits
explicit product/security approval and paired native acceptance. NSH1 and
the existing wire have not changed.

## M03 read-only diagnostics

Use the existing authenticated private process pair from the same build. The JSON Lines envelope stays nanshe.resident-client/1. Replace SESSION with the current ready event's session. The turn number is the integer submit request ID in that session.

```json
{"op":"status","session":"SESSION"}
{"op":"diag","session":"SESSION","turn":1}
```

The matching event contains an accounting object under nanshe.diag/1. Status is also included on ready and after settlement. Unknown turns and prior sessions are rejected. Neither command submits a request, opens an extension, acknowledges a delivery, refreshes idle expiry or writes history. During delivery the normal receipt deadline still applies. For the interactive resident.py operator enter **status**, **diag** (latest) or **diag 1** between prompts. Slash-prefixed forms also work. The operator uses sequential IDs starting at one.

Status includes readiness, active_request, latest operation, residency, load_serial, backend, model, tokenizer, last sampled process RSS and peak bytes if available, by_turn, by_model and tokens. A model ID denotes a loaded instance identified by profile and session, not an immutable hash of model weights. Tokenizer denotes the loaded model's llama.cpp vocabulary. Each private session serves one conversation and one loaded model. Restart or recovery creates a fresh accounting scope even when committed history is reopened. Retain at most the 16 service requests. No persistent billing totals.

Each diag row includes conversation, request, correlation, ticket, terminal result, committed flag and ordered operations. Operation and call IDs are local to their parent. Sum leaf calls once only. Never add operation, model and turn rollups together. Duration is measured in milliseconds. Per-call stop is the internal generation stop enumeration. Retries due to context admission retain the measured logical prompt, even with zero successful prefill. Superseded drafts remain charged. A permitted research fallback now runs one additional synthesis stage with the remaining generation budget and original deadline, withholding previews and delivering the extract first. Each stage and any context retries are separate calls.

- input counts the actual formatted tokens from llama_tokenize. evaluated_min counts only successfully decoded prompt batches. A partially aborted batch cannot establish exact physical work.
- output counts accepted non-terminal generated tokens. sampled also includes end-of-generation draws. total is logical input plus output, never a bill or a proxy for physical compute.
- complete=false means the view is provisional, interrupted or missing an observation. Unknown call input is null. Aggregates show only known subtotals. No estimates are used. No-model operations accrue zero model tokens. evidence_bytes measures bytes returned to Core including its operation label, not transport traffic. Filesystem, network and audio costs are not tokenized as metrics.
- The private launcher requests accounting with a control bit. Progress is optional. A bounded correlated SDP1 summary on retirement replaces provisional measurements. NSH2 frames, the final payload and history format are unchanged. No prompt, model path, source content or credentials are copied into accounting.

Run the CPU demonstration with a scripted research build from Resident.md to exercise two-call fallback, context retry, cancellation, failure, CLI inspection and restart.

```bash
python3 -B integration/nsh2_sdp1/diag_demo.py build/scripted/nanshe-packet
```

## M04 single-slot model scheduling

This opt-in bridge feature uses the existing resident CPU executable, private history and governor. From a built Linux checkout run the two-role demonstration without model downloads.

```bash
python3 -B integration/nsh2_sdp1/multiplex_demo.py build/chat/nanshe-packet
```

The demo creates two synthetic GGUFs in temporary private storage. For real weights create a trusted local models.json. Adjust absolute paths and the memory budget for the host. The positional profile and model must match the answer binding. The catalog supplies per-model thread limits and the shared pool ceiling. Only use trusted local model storage, restrict writers, and restart after changing the configuration or weights.

```json
{
  "contract":"nanshe.models/1",
  "pool_mib":8192,
  "roles":{"answer":"general","analysis":"reviewer"},
  "routes":{"list":"analysis","search":"analysis"},
  "models":[
    {"id":"general","path":"/models/granite.gguf","profile":"granite","roles":["answer"],"backend":"cpu","enabled":true,"threads":2,"min_ram_mib":2048},
    {"id":"reviewer","path":"/models/qwen.gguf","profile":"qwen4","roles":["analysis"],"backend":"cpu","enabled":true,"threads":2,"min_ram_mib":4096}
  ]
}
```

```bash
python3 -B integration/nsh2_sdp1/resident_client.py build/chat/nanshe-packet "$HOME/.nanshe-mux" 1a2b3c4d5e6f708192a3b4c5d6e7f809 granite /models/granite.gguf --catalog models.json
```

Use a fresh key and private directory, or supply the retained --pin to reopen an existing conversation. Replace SESSION with the ready session. Continue using the ordinary staged receipt protocol. An explicit selection overrides the route binding, subject to enabled state and compatible role. The optional model field must name a compatible stable catalog ID. A submit cannot provide a path, thread limit or backend.

```json
{"op":"status","session":"SESSION"}
{"op":"submit","session":"SESSION","request":1,"selection":{"role":"analysis","model":"reviewer"},"text":"Explain this algorithm."}
```

With settings present the bridge runs the same pure Core planner in a short-lived model-free endpoint process over private stdin. Optional routes map chat, list, search, research and inspect to either role. Without settings the planned route is chat. The default binding is answer. Selection governs the entire request, including retries and fallback. Research and other extension permissions stay separate. Changing an enable flag does not preload a model. CPU only. CUDA entries report backend_unavailable, with no CPU fallback.

Catalog size is bounded to 16 KiB and two to eight local entries. Availability is preflight eligibility, not proof of a load. The per-entry RAM hint and file size must fit the configured pool. The engine checks actual GGUF metadata, host capacity and reservations. One model slot, one active turn, up to 16 launch attempts per bridge lifetime including recovery and 16 submitted inference turns per service session. Same-ID requests reuse the worker. A change positively retires the previous process, then opens the next with the last confirmed conversation pin. No simultaneous inference. A failed switch leaves the slot empty. Another valid submit can refill it. Unconfirmed retirement holds the bridge.

Status includes a redacted catalog, resident and loading IDs, attempts, confirmed loads, reuses, process retirements and generation. The per-worker terminal load_serial and unloads remain local to the child. Use catalog counters across transitions. Before negotiation a loading event issues a scoped load ticket. Cancel with the existing cancel shape and that request/ticket. transition_cancelled or transition_failed ends the pre-inference request without a receipt or committed turn. After loaded, wait for accepted and use its distinct worker ticket for NSH2 cancellation. Load tickets cannot stop inference. Status and diag retain historical per-model attribution, role, planned operation, generation and admission decision. Token counts use each selected model's own vocabulary. Combined counts are arithmetic only and do not imply equivalent compute. Transition-only attempts have no inference record. The Windows private DLL must match this launcher. Windows runtime qualification is pending.

## Core M05 | Workspace turns

The same local resident-client/1 submit accepts four additional boolean settings.
Absent workspace flags are false. Keep all four original flags. An operator must
also explicitly enable each used ID in the private extensions/extensions.txt
(NSEXT1 followed by one ID and 0 or 1 per line, including local_notes and
online_research). Put one canonical absolute path to a trusted local project in
extensions/workspace.txt beside it. Keep this private state outside the project.
Only authorise projects suitable for disclosure to the local model and conversation
journal. Do not point at an untrusted writable checkout or secrets. No client root,
command, executable, revision or shell expression is accepted.

Example submit after ready, replacing SESSION with the negotiated session ID

    {"session":"SESSION","op":"submit","request":1,"text":"Find symbol OrchardCount","settings":{"local_notes":false,"online_research":false,"online":false,"fallback":false,"project_context":true}}

Add routes to the existing models/1 catalog as needed, for example
`"routes":{"lookup":"analysis","overview":"analysis","read":"analysis","status":"analysis","log":"analysis","summary":"analysis","failures":"analysis","research":"answer"}`.
For single-operation messages use the following forms. Commands below are case-insensitive, retaining argument case.

| Message | Setting | Plan and registered operation |
|---|---|---|
| Inspect project | project_context | overview |
| Find symbol OrchardCount | project_context | lookup (text match) |
| Read file README.md | local_files | read (first 20 lines) |
| Show Git status | git_workspace | status |
| Show recent commits | git_workspace | log |
| Show build summary | build_evidence | summary |
| Show test failures | build_evidence | failures |

The model receives quoted untrusted evidence. Final delivery includes a tagged
excerpt (workspace payload up to 640 bytes, explicit clipping marker). Only the
original user message selects a function. Neither generated output nor evidence
can dispatch another operation. Research retains its independent 768-byte limit.
Use request, correlation, ticket and receipt as before. diag shows the plan,
extension result, bytes and elapsed time separately from answer model calls.
A rejected preflight has no ticket. Worker refusal has no committed turn.

Use matching endpoint, bridge and Windows DLL. Workspace flags use an optional
third private control byte only. Public NSH2 and SDP1 remain unchanged.
Git requires a plain local .git directory and simple core or remote/branch
configuration. Linked worktrees, custom filters, includes and other configuration
are refused. The Linux integration build supplies the registry's missing run_git
primitive at configure time, guarded by exact stub match. It needs GNU libc
with posix_spawn_file_actions_addclosefrom_np and /usr/bin/git. No shell, writes,
remote operations, user-selected arguments or builds. Windows uses the existing
adapter. The demo creates its own temporary repository and fixture commits.

From the product root, for the Linux offline CPU demonstration including scripted research

    cmake -S integration/nsh2_sdp1 -B build/chat -G Ninja -DCMAKE_BUILD_TYPE=Debug -DGGML_NATIVE=OFF -DNANSHE_ENABLE_LLAMA=ON -DNANSHE_ENABLE_NET=ON -DNANSHE_CUDA_BUILD=OFF -DNANSHE_ENABLE_PDFIUM=OFF -DCORE_ROUTE_FIXTURE=ON
    cmake --build build/chat --parallel 5
    python3 -B integration/nsh2_sdp1/workspace_demo.py build/chat/nanshe-packet

Never use CORE_ROUTE_FIXTURE for live results. Without it the demo omits the web
turn. Synthetic weights exercise inference and attribution only.

## Core M06 | Multiple operations in one turn

Use the same submit and receipt protocol. Example with the ready session ID

    {"session":"SESSION","op":"submit","request":1,"text":"Inspect the latest local commit, identify affected source functions, and check whether the available tests passed.","settings":{"local_notes":false,"online_research":false,"online":false,"fallback":false,"git_workspace":true,"project_context":true,"build_evidence":true}}

The short form is "Review latest commit". Configure models/1 routes with
`"review":"analysis","detailed":"answer"` to use different roles. Both
default to answer. Explicit selection still works. Enable all three IDs
in extensions.txt and authorise the workspace as above.

1. git_workspace/show uses HEAD and records the resolved commit. Up to three distinct
   candidate identifiers from a signature-like added line can feed lookup.
2. project_context/lookup searches the working tree. A match must reference
   the changed path. This is a textual hint, not a semantic impact analysis.
3. build_evidence/summary reports available local counts independently of lookup.
   A positive failure count also selects build_evidence/failures for an excerpt.
   These reports do not establish that tests ran against that commit.
4. One answer stage receives the combined evidence. Missing matches and reports
   are explicit partial evidence. A completed response may report those gaps.
   Missing authority or an unusable commit refuses the review.

"Research in detail: QUESTION" requests a short research answer plus the
registered detail result. Comparisons starting with "Compare " mentioning
"latest ", "current " or "API differences" select the same plan. Both online
and online_research must be true and the extension enabled. Only the user's
question goes to research. No workspace data is forwarded. The model sees the
bounded cited extract. Core M07 calls detail with view=records, max_bytes=8192,
following both cursor and byte offset. Up to six pages (49152 bytes) and 128
records share the workflow deadline. The same server-created session from the
authenticated handshake scopes ask and detail. The caller cannot set the scope
or supply a reference. The appendix preserves source metadata, numbered claim
links, conflicts, unknowns, failures and incomplete states. It omits duplicate
passages and search queries. The 12000-byte output budget applies to that
projection only. Inconsistent, oversized or incomplete page chains are marked
partial rather than spliced across sessions. The existing short research route is unchanged.

Workflow prompts are capped at 200 UTF-8 bytes. Up to seven registered calls,
no extension retries, 15-second cooperative workflow budget, 1024-byte composed
input limit before history, one synthesis stage with at most four history
reductions. Synchronous adapters can finish their bounded call before Stop
is observed. Linux Git polls during subprocess waits. Research uses ScopedStopCheck.
Use existing cancellation tickets. The diag operations array includes ordered IDs,
depends_on, outcome, evidence size, elapsed time and measured inference attempts.
A context refusal counts tokenized input separately from evaluated_min.

Run the M05 fixture build above and then

    python3 -B integration/nsh2_sdp1/workflow_demo.py build/chat/nanshe-packet

Only scripted mode runs the research cancellation and comparison example.

### M07 capability boundary

Optional boolean setting `evidence_integrity` on review requests reserves
the registered summary operation for the authorised project root. Capability
is currently held. No archive is opened. Diagnostics report refusal and the
response explicitly states that the checksum is unverified. Future checksum
agreement establishes byte consistency only. Neither report counts nor local
checksums prove authorship, commit binding or remote publication.

The scripted workflow demo checks two changed functions, a missing report,
the held capability, Stop and recovery, and multi-page comparison. It adds
two artificial pagination boundary sources to four scripted research sources
to exercise continuation inside a JSON-escaped excerpt. No additional claims
are attributed to those boundary records. The fixture also tries the reference
from a different session and requires unknown-ref before accepting the response.
