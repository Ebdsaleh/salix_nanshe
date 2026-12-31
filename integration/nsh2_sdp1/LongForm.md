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
  modes. The prompt and answer still have separate 1024 and 16384 byte limits.
  Responses averaging over two bytes per token can hit the body bound first.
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
