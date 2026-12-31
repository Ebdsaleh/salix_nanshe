# Resident generation limits, nanshe.longform/1

Query the exact executable with `--describe-longform`. Require the contract
and ranges before offering the extended launch. The legacy service and
resources descriptions keep their old bounds. No NSH2 frame, SDP1 envelope,
capability mask or Final field changes. Rebuild C++ callers with matching headers.

## Trusted resident launch

Pass `--context 12288 --tokens 8192 --generation-ms 1800000` to the
existing resident client or operator when starting a new session. Equivalent
C++ ModelPolicy fields are context, tokens and generationMs. Use persistent
supervised launch only. The child receives canonical --name=value arguments,
omitting tokens for automatic mode. The Windows bridge exports
`resident_longform_v1` with the additional context and generationMs arguments
before the PID pointer. Existing exports retain their signatures.

* Context defaults to 2048. Request 256..16384 positions in multiples of 256.
  Model training support and admitted memory can reduce it or refuse startup.
  The KV charge scales with the chosen window. Check actual placement and
  resource reports before describing the model as GPU resident.
* Output 1..8192 is a ceiling. Zero (also omitted in the extended client)
  selects automatic planning. Backend targets half the window with a floor
  of 1024 for QuickChat or 1536 otherwise. Formatted input including history,
  a 16-position guard, governor pressure and the 8192 ceiling constrain both
  modes. Legacy offers use 1024 and 16384 bytes. See the capacity opt-in below.
  On legacy offers, responses averaging over two bytes per token can hit the body bound first.
* Setting generationMs to 1000..3600000 opts in. Zero in the C++ policy
  or omitting the CLI option keeps legacy launch behaviour. It bounds elapsed
  work from prompt completion, including prefill. Backend may grant less
  using measured input, intent and CPU/CUDA allowances. Slices do not reset
  time or output counters. No new model-load or idle allowance.
* Use ModelPolicy::promptComplete with connection and prompt timestamps on
  the same monotonic clock. Preserve handshake and acceptance limits. Allow
  10 seconds after the turn for settlement and a receipt horizon of the
  connection time plus generationMs plus 25000 ms. Keep earlier cancel,
  terminal and ACK limits. Update client watchdogs with the same launch
  policy. Never extend an in-flight turn by resending the prompt.

Request existing resident diagnostics (N flag 32). U observations are
provisional. D carries the final bounded replay. A planned call may include

    seq budget requested_context context requested_output available resource_cap effective slice_tokens generation_ms planned_ms

Zero resource_cap means no extra token restriction. planned_ms is remaining
planner time at sampling setup, not elapsed time. The resident-client diag
call exposes budget with automatic and nullable resource_cap. Treat absent
measurements as unavailable. Use typed Final for actual counts and reason.
Only acknowledged completed replies advance history. Keep token-limit (4),
deadline (7), cancellation (8) and other incomplete output outside committed
history even when useful previews arrived.

## Session turnover

Endpoint.cpp reserves at most 16 authenticated channels per resident and
the Windows controller checks the same limit. Each turn consumes a channel.
The boundary is independent of idle retirement and explicit Stop Model.
After the last acknowledged turn retire positively, reacquire resources,
authenticate a new instance and reopen the same conversation using the
verified last pin. Do not reuse tickets or guess history after disconnect.
Do not restart after an explicit Stop. No background keepalive is needed.

## Offline developer reproduction

From the product root with a llama-enabled integration build in i, run

    python3 -B integration/nsh2_sdp1/longform_demo.py i/nanshe-packet quick
    python3 -B integration/nsh2_sdp1/longform_demo.py i/nanshe-packet deadline
    python3 -B integration/nsh2_sdp1/longform_demo.py i/nanshe-packet cap
    python3 -B integration/nsh2_sdp1/longform_demo.py i/nanshe-packet

These use synthetic GGUF weights and actual CPU inference. The deadline
witness assumes 8191 tokens take longer than one second. Native MSVC,
trained CUDA placement, long-answer quality and VCCC pairing require their
own evidence.

## Message capacity B01 — opt-in alongside long-form timing

Query the authenticated peer's pinned executable locally with
`--describe-capacity`. Require the exact values below before using this
profile. Discovery does not authenticate a peer or change an established session.

    {"contract":"nanshe.capacity/1","prompt_bytes":4082,"body_bytes":65536,"snapshot_bytes":73728,"max_pairs":4,"mask":48}

Offer Hello payload little-endian u32 **65536, 4082, 48** (body first).
Require exact Caps echo and existing Session verification. Wire.cpp accepts
this pair or the legacy positive limits up to 16384 and 1024. Mixed and
larger offers fail closed. Legacy --describe-service and --describe-longform
still report their base values. The new pair overrides byte ceilings only.
An older endpoint rejects this offer. Never auto-resubmit to downgrade.
No new frame types or fields. The old NSH1 and generic worker limits remain.

Count UTF-8 octets after encoding and before SDP1. No terminator counts.
Keep the whole literal user string. Service.cpp reserves 14 bytes for
"Current user: " inside the existing 4096-byte stage. Optional prior pairs
fit whole, newest first. Evidence must also fit or the operation can be
refused. The existing user URL bound remains 1024. Model context can still
refuse a byte-valid message. A larger prompt needs Backend agreement on
MaxStageUserBytes and MaxHistoryFormattedBytes and the actual tokenizer path.
Output remains subject to GenerationTurn, the negotiated cap, Backend's
65536-byte maximum, tokens, pressure and time. 128 KiB would also exceed
the current single record and snapshot limits.

* Allow 4180 bytes per framed prompt, 65634 per framed Body and 65611
  per P preview including discriminator. Each text packet has 74 bytes
  overhead and the NSH2 header is 24 bytes. The 73840-byte transport
  maximum remains unchanged. The final body stays atomic. Multiple P
  packets are provisional complete UTF-8 prefixes, never independent
  transcript fragments. Verify monotonic extension and display only the
  delta. Verify the entire Body, ticket, 80-byte Final length and SHA-256,
  positive end and receipt before advancing the pin. Stop 6 is the byte
  limit. No partial, cancellation, malformed or missing receipt can commit.
* Snapshot CTX1 is still a single SDP1 object. Start with 73728 minus
  126 bytes. Starting at the newest acknowledged pair and going backwards,
  charge 245 + user bytes + reply bytes per pair. Stop at the first pair
  that cannot fit or four pairs. Keep that suffix in chronological order.
  A maximum pair uses 69989 bytes inclusive. Do not trim individual rows.
  Recompute this suffix during receipt validation. Store the complete
  display transcript separately. The model's marked assistant replay
  projection remains 1024 bytes. Older clients cannot safely reopen
  expanded rows. Preserve the pin and require a capacity-aware client.
* VCCC must update its matching compile-time constants, composer limit,
  input buffers (plus NUL), journal bounds, replay and copy checks together.
  Rebuild all linked Core C++ objects. Exercise mixed-version refusal,
  cancellation, full UTF-8 copy, restart and byte-limited partial output.
  The synthetic CPU test runs as part of sdp1.resident and separately via
  `python3 -B integration/nsh2_sdp1/capacity_demo.py i/nanshe-packet`.
