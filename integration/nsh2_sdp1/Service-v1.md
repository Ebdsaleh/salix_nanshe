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

The governor charges the whole weight file against fresh known available RAM after reserve. This excludes unknown future KV and scratch costs and cannot guarantee peak RSS. A cooperative pressure check samples at most every 250 ms during generation and latches a stop on low or unknown memory. Model loading precedes the handshake. Bound start separately and keep the controller responsive.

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
ctest --test-dir ../packet-build -R '^sdp1\.(vectors|golden|service)$' --output-on-failure
```

Expect the first answer to contain the previous fixture reply and the second to return `White willow is Salix alba [1].` with separate source metadata. Research requires a network-enabled build. The fixture uses a scripted hop only. A real model requires an explicit approved page or search gesture. Questions over 200 UTF-8 bytes are refused before acquisition. The existing fetcher, destination checks, TLS policy, DPM1 and DPR1 remain in force.

With llama.cpp enabled, conformance generates small untrained Granite and Qwen2-format files locally and exercises CPU prefill, sampling, EOG, refusal and limited decode. The synthetic answer is `Z`. The Qwen2-format file tests the Qwen4 profile path. Production model quality, GPU execution, live HTTPS and Windows behaviour require their own evidence.
