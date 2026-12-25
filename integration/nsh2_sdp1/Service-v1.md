# Nanshe local service v1

Nanshe owns this optional single-turn endpoint. The identifier `nanshe.nsh2-sdp1/1` versions the controller interface. The existing experimental wire mask remains **0x30**. Production activation remains held. See [wire details](README.md#experimental-compatibility-decision), [binary layouts](service-v1.json), [Windows launch](Windows.md) and [success and cancellation vectors](golden.json).

## Discover and launch

Run `nanshe-packet --describe-service` without a connection. Inspect its JSON for the exact contract, profiles, limits, research build support and CUDA build flag. Discovery creates no session or network authority. CUDA support in the build cannot prove GPU execution. Older builds may omit discovery. Use their previously pinned fixture contract only. Reject incompatible masks or versions. Never silently downgrade to text, NSH1 or another model.

Use the authenticated [Linux launcher](run_turn.py) or [Windows launcher](WinLaunch.h). Rebuild Windows callers using the extended Options structure. Its policy defaults preserve old argument lists. A model path selects Granite unless policy.qwen is true. A trusted controller selects the asset, conversation, pin, route and policy for each user gesture. Append each setting at most once in canonical decimal form after the model path or fixture. Never accept any setting from a packet.

| Option | Applies to | Meaning |
| --- | --- | --- |
| `--tokens=N` | All | 1–2048. Omission preserves the existing backend budget. |
| `--threads=N` | Models | 1–4. The governor may lower the default ceiling of four. |
| `--model-mib=N` | Models | Positive uint32 weight-file allowance in MiB. Omitted means only host admission applies. |
| `--gpu-layers=N` | Models | 0–128. Default CPU. An unavailable GPU request fails without CPU fallback. |
| `--ram-mib=N` | Models | Positive uint32 total admission ceiling in MiB. Omission keeps the host headroom test. |
| `--load-ms=N` | Models | 1–120000. The default is 120000. The handshake and turn retain their own clocks. |

## Local startup supervision v1

Use `--describe-startup` separately. Verify `contract=nanshe.startup/1`, matching service ID and the selected profile in `--describe-service`. The latter keeps the original closed v1 schema. Older builds may reject the new probe. Never infer readiness or silently change profiles on probe failure. The existing Hello, mask, SDP1, Final, Ack and context bytes are unchanged.

The Linux operator client selects supervision for model turns. A direct supervising launcher places `--startup-v1` immediately after the trusted model path and before limits. Windows clients opt in through [Options](Windows.md). Never pass the flag with the fixture. Legacy unsupervised endpoints preserve generic exit 2 on startup rejection. Discovery, operator input errors and malformed invocations have no NSH2 result.

The child checks a trusted single-file GGUF v2/v3 before calling llama.cpp. The bounded parser inspects at most 128 MiB of header and metadata with at most 4096 keys and 65536 declared tensors. It checks duplicate keys, split count, architecture, template, layer and attention geometry and training context (64 through 16777216). The loader still validates tensors. The Granite profile requires the existing Granite 3.3 formatter. Qwen4 uses the existing Qwen family architecture check and native template. Only install vetted weights in a stable trusted directory. Size and modification time checks detect some accidental changes during startup. They cannot authenticate model contents or prevent every path race. No research response, packet or snapshot can select weights.

The service charges the whole file, estimated f16 KV at 2048 positions using the model's attention geometry, and 64 MiB working allowance against both fresh headroom and any total ceiling. Available host RAM is reduced by the governor reserve (larger of 256 MiB or 20 percent of total). Linux also accounts for a finite cgroup-v2 ceiling where visible at the mounted root. A stale or absent RAM sample refuses admission. Pressure checks latch on low or unknown headroom during load and generation with a 250 ms sampling interval and a fresh post-load check. A positive GPU layer request requires the GPU backend and free memory above its reserve before loading and again before publication. No CPU retry. Configured layers cannot attest actual offload. Admission estimates do not limit peak RSS or guarantee survival of an OS OOM kill.

Each reference controller allows one outstanding model child with no queue. Separate controller processes need their own scheduling. The caller measures a monotonic budget from launch and the endpoint checks its own startup deadline. Parent loss, loss of the Linux socket or revocation of the Windows permit stops loading cooperatively, including at tensor progress and before publishing the context. A blocking OS or backend call can outlive this deadline. On a missed deadline close the link and withhold the slot until the original process exits. Never terminate a PID by name, infer retirement from elapsed time or replay the prompt. The sample waits up to one extra second after abandonment. The Linux reaper observes a late exit while the controller remains alive. Windows retains the handle until a later admission can observe exit. Keep an uncertain store isolated for reconciliation.

Read the [exit map](service-v1.json) only for a supervised, authenticated launch before Hello. Exits 40–46 cover file and profile admission, 47–53 cover backend and resources, 54–55 report observed cancellation and timeout, and 56–61 cover allocation, loader, context, file change and internal errors. Exit 56 requires a caught allocation exception. A loader that simply returns failure reports its stage. Process loss, malformed bootstrap and unexpected exits cannot establish the cause. A pre-Hello failure creates no ticket, CancelAck, Final, receipt or new pin. A Stop after Accepted must use NSH2.

On Linux, `run_turn.py` exits 4 with one startup JSON object on supervised launch or readiness failure. Read `trigger` for the controller observation, `reason` for a known child reason or local cause, and `process_exit` for the observed code or null. `retired` requires observed exit. `quarantined` means this attempt left a live or unconfirmed process. A busy refusal launched no child. Keep the old pin. Example for an unavailable requested CUDA backend follows.

```json
{"contract":"nanshe.startup/1","phase":"startup","profile":"granite","backend_requested":"cuda","reason":"cuda_unavailable","trigger":"unconfirmed","process_exit":48,"retired":true,"quarantined":false,"receipt":"none"}
```

## Transaction and recovery

1. Authenticate the supervised process on the local transport. Negotiate Hello and exact Caps, then validate Session and bind the supplied process ID. Use one nonzero 32-digit lowercase hex conversation key across turns. Derive fresh correlation from the epoch, nonce, key and route as specified in the wire details. Never reuse a ticket from another session. SHA-256 detects corruption. Process checks provide local peer identity. Neither encrypts the transport.
2. Supply the last acknowledged snapshot only with its independently retained digest, then any approved Page and exactly one Prompt. Data frames carry complete SDP1 packets. Text is passive literal UTF-8. The only binary format is the bounded context envelope. Sequence, correlation, length, kind, MIME or integrity mismatch invalidates the exchange. No raw fallback.
3. A pre-admission refusal has ticket zero. Otherwise bind Accepted to this turn. Send at most eight Cancel frames with the session nonce and ticket. CancelAck statuses 1 and 2 mean requested or already requested in queued/running state. Status 3 means cancelled before start and 4 means already finished. Both use the finished phase. A control crossing the seal can consume a sequence without an acknowledgement. Only Final settles the outcome. Show an unconfirmed Stop after five seconds without confirmation.
4. Check the Source when present, decoded Body and 80-byte Final as a single result. The schema lists numeric codes and field order. Refused and Failed carry no answer. Partial and Cancelled prefixes stay out of history. A completed research response must include [1] and cannot cite a different numeric index. This is a reference check. The client must still treat every source and answer as untrusted.
5. Use the earliest applicable absolute deadline in the schema. Wait for positive server End before the next-sequence Ack and client End. Require successful child exit and retirement. Compare every saved row to the prior authenticated transcript plus this exact correlation, Ack sequence, Final, user and answer, retaining the last four complete pairs. Atomically persist the new digest and snapshot together only after successful verification. A mismatch, lost positive end, timeout or process loss leaves history uncertain. Preserve the last trusted pin, surface the error and reconcile explicitly. Never replay automatically.

For model context the service projects bounded excerpts, escapes saved line breaks and can remove only oldest whole pairs to fit the stage. It retries only a pre-decode context refusal. If the current user alone exceeds the window, expect Refused with stop 13 and diagnostic 2. No sampled work is retried. The durable transcript is independent of projection. Use separate private stores and keys for different model identities. CTX1 encodes the fixture distinction and cannot attest a model file.

## Reproduce without a client dependency

Use the [standalone build and first-turn example](README.md#reproduce). With the same shell variables and a saved first turn, replay into a fresh store or exercise a scripted source.

```sh
fresh=$(mktemp -d)
printf recall | python3 -B "$client" "$bin" "$fresh" "$key" "$pin" --fixture --context-file "$store/$key.sdp"
printf willow | python3 -B "$client" "$bin" "$(mktemp -d)" "$key" new --fixture --scripted --search-open-first
ctest --test-dir ../packet-build -R '^sdp1\.(vectors|golden|service|lifecycle|controller.model_vccc)$' --output-on-failure
```

Expect the first answer to contain the previous fixture reply and the second to return `White willow is Salix alba [1].` with separate source metadata. Research requires a network-enabled build. The fixture uses a scripted hop only. A real model requires an explicit approved page or search gesture. Questions over 200 UTF-8 bytes are refused before acquisition. The existing fetcher, destination checks, TLS policy, DPM1 and DPR1 remain in force.

With llama.cpp enabled, conformance generates small untrained Granite and Qwen2-format files locally and exercises CPU prefill, sampling, EOG, refusal and limited decode. The synthetic answer is `Z`. The Qwen2-format file tests the Qwen4 profile path. Production model quality, GPU execution, live HTTPS and Windows behaviour require their own evidence.

Set `VCCC_CLIENT_ROOT` to a compatible read-only checkout for the optional model pairing test. With llama.cpp enabled, `sdp1.controller.model_vccc` exercises the real non-fixture client journal over the Linux process adapter. Both synthetic profiles complete a turn, withhold a partial answer from history, and complete another turn after restart. The Windows equivalents are `sdp1.windows.startup` and `sdp1.windows.model_vccc`. Run them on Windows for native evidence.
