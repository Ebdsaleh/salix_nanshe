# Nanshe local service v1

New controllers should also check [message capacity B01](LongForm.md#message-capacity-b01--opt-in-alongside-long-form-timing). Legacy discovery remains unchanged.

See [resident long-form limits](LongForm.md) for the opt-in policy.
Nanshe owns this optional single-turn endpoint. The identifier `nanshe.nsh2-sdp1/1` versions the controller interface. The existing experimental wire mask remains **0x30**. Production activation remains held. See [wire details](README.md#experimental-compatibility-decision), [binary layouts](service-v1.json), [Windows launch](Windows.md) and [success and cancellation vectors](golden.json).

## Discover and launch

Run `nanshe-packet --describe-service` without a connection. Inspect its JSON for the exact contract, profiles, limits, research build support and CUDA build flag. Discovery creates no session or network authority. CUDA support in the build cannot prove GPU execution. Older builds may omit discovery. Use their previously pinned fixture contract only. Reject incompatible masks or versions. Never silently downgrade to text, NSH1 or another model.

Use the authenticated [Linux launcher](run_turn.py) or [Windows launcher](WinLaunch.h). Rebuild Windows callers using the extended Options structure. Its policy defaults preserve old argument lists. A model path selects Granite unless policy.qwen is true. A trusted controller selects the asset, conversation, pin, route and policy for each user gesture. Append each setting at most once in canonical decimal form after the model path or fixture. Never accept any setting from a packet.

| Option | Applies to | Meaning |
| --- | --- | --- |
| `--tokens=N` | All | 1–2048. Omission selects adaptive budgeting. See [resident automatic completion](AutomaticCompletion.md). |
| `--threads=N` | Models | 1–4. The governor may lower the default ceiling of four. |
| `--model-mib=N` | Models | Positive uint32 weight-file allowance in MiB. Omitted means only host admission applies. |
| `--gpu-layers=N` | Models | 0–128. Default CPU. An unavailable GPU request fails without CPU fallback. |
| `--ram-mib=N` | Models | Positive uint32 total admission ceiling in MiB. Omission keeps the host headroom test. |
| `--context=N` | Models | Maximum allocated window in steps of 256 from 256 through 2048. Default 2048. |
| `--rss-mib=N` | Models | Positive uint32 ceiling on sampled process RSS or working set. Omission disables this additional check. |
| `--vram-mib=N` | CUDA requests | Positive uint32 ceiling for device estimates and allocated device buffers. |
| `--load-ms=N` | Models | 1–120000. The default is 120000. The handshake and turn retain their own clocks. |

## Local startup supervision v1

Use `--describe-startup` separately. Verify `contract=nanshe.startup/1`, matching service ID and the selected profile in `--describe-service`. The latter keeps the original closed v1 schema. Older builds may reject the new probe. Never infer readiness or silently change profiles on probe failure. The existing Hello, mask, SDP1, Final, Ack and context bytes are unchanged.

The Linux operator client selects supervision for model turns. A direct supervising launcher places `--startup-v1` immediately after the trusted model path and before limits. Windows clients opt in through [Options](Windows.md). Never pass the flag with the fixture. Legacy unsupervised endpoints preserve generic exit 2 on startup rejection. Discovery, operator input errors and malformed invocations have no NSH2 result.

The child checks a trusted single-file GGUF v2/v3 before calling llama.cpp. The bounded parser inspects at most 128 MiB of header and metadata with at most 4096 keys and 65536 declared tensors. It checks duplicate keys, split count, architecture, template, layer and attention geometry and training context (64 through 16777216). The loader still validates tensors. The Granite profile requires the existing Granite 3.3 formatter. Qwen4 uses the existing Qwen family architecture check and native template. Only install vetted weights in a stable trusted directory. Size and modification time checks detect some accidental changes during startup. They cannot authenticate model contents or prevent every path race. No research response, packet or snapshot can select weights.

The service checks fresh RAM headroom and file, KV and working allowances before allocating. See [resource supervision](#resource-supervision-v1) for the selection rules. Admission cannot guarantee survival of a sudden OS or backend allocation failure.

Each reference controller allows one outstanding model child with no queue. Independent model processes sharing the same local registry also use [aggregate reservations](#aggregate-reservations). The caller measures a monotonic budget from launch and the endpoint checks its own startup deadline. Parent loss, loss of the Linux socket or revocation of the Windows permit stops loading cooperatively, including at tensor progress and before publishing the context. A blocking OS or backend call can outlive this deadline. On a missed deadline close the link and withhold the slot until the original process exits. Never terminate a PID by name, infer retirement from elapsed time or replay the prompt. The sample waits up to one extra second after abandonment. The Linux reaper observes a late exit while the controller remains alive. Windows retains the handle until a later admission can observe exit. Keep an uncertain store isolated for reconciliation.

Read the [exit map](service-v1.json) only for a supervised, authenticated launch before Hello. Exits 40–46 cover file and profile admission, 47–53 cover backend and resources, 54–55 report observed cancellation and timeout, and 56–61 cover allocation, loader, context, file change and internal errors. Exit 56 requires a caught allocation exception. A loader that simply returns failure reports its stage. Process loss, malformed bootstrap and unexpected exits cannot establish the cause. A pre-Hello failure creates no ticket, CancelAck, Final, receipt or new pin. A Stop after Accepted must use NSH2.

On Linux, `run_turn.py` exits 4 with one startup JSON object on supervised launch or readiness failure. Read `trigger` for the controller observation, `reason` for a known child reason or local cause, and `process_exit` for the observed code or null. `retired` requires observed exit. `quarantined` means this attempt left a live or unconfirmed process. A busy refusal launched no child. Keep the old pin. Example for an unavailable requested CUDA backend follows.

```json
{"contract":"nanshe.startup/1","phase":"startup","profile":"granite","backend_requested":"cuda","reason":"cuda_unavailable","trigger":"unconfirmed","process_exit":48,"retired":true,"quarantined":false,"receipt":"none"}
```

## Resource supervision v1

Probe `nanshe-packet --describe-resources` for `nanshe.resources/1` before passing new options. This separate local probe reports the CPU model build, detected thread count, process RSS, available RAM, CUDA device availability and reported free and total VRAM. Recheck at launch. Never use a probe to grant a session. Old probes, wire negotiation, controller defaults and history formats stay compatible. A client that requires a cap must refuse an older endpoint that cannot enforce it.

For a supervised model the Linux operator can add `--resources`. The launcher passes `--startup-v1 --resources-v1` in this order after the path and before limits. After observed child exit it reads one optional ASCII JSON object of at most 2048 bytes plus a newline on child stdout. See [Windows delivery](Windows.md#local-resource-report). The operator exposes it as `resources` on a confirmed result or startup rejection. Missing or invalid reports give null. The report is private diagnostic data. It never changes a receipt, grants retry permission or enters NSH2, SDP1, conversation context or source evidence.

| Field group | Interpretation |
| --- | --- |
| `requested`, `gpu_layers_requested`, `placement` | Local CPU/CUDA request and observed cpu_buffers, cuda_buffers or unavailable. A device buffer cannot prove a kernel ran. Keep the Final backend and telemetry separate. |
| `samples`, `rss_initial_bytes`, `rss_loaded_bytes`, `rss_after_release_bytes`, `rss_peak_bytes` | Host samples, pre-load, post-load, after worker destruction and OS process high water. The last snapshot precedes process exit. Allocator retention can leave pages resident. |
| `ram_available_min_bytes`, `commit_free_min_bytes`, `cgroup_high_bytes`, `cgroup_peak_sample_bytes` | Minimum observed available RAM, Windows available commit, Linux visible memory.high and highest sampled memory.current. Linux also bounds RAM by finite memory.max at the mounted cgroup v2 root. Nested limits outside that view may be missing. |
| `file_bytes`, `tensor_bytes`, `model_buffer_bytes`, `context_buffer_bytes`, `compute_buffer_bytes`, `batch_tokens` | GGUF file size, logical tensor bytes, llama.cpp buffer breakdown and configured batch capacity. These quantities overlap. Never sum them with RSS. |
| `kv_positions_peak`, `kv_used_estimate_bytes`, `kv_estimate_bytes`, `scratch_estimate_bytes` | Maximum sampled sequence extent, estimated occupied and planned F16 KV bytes from attention geometry, and 64 MiB working allowance. Context allocation can include padding or other state. |
| `vram_free_before_bytes`, `vram_free_min_bytes`, `vram_total_bytes`, `device_buffer_bytes`, `device_model_bytes`, `vram_estimate_bytes` | Device-reported free/total memory and non-host buffer totals including the model subset. Projection uses the requested fraction of layers times file plus KV, rounded up, plus the working allowance. |
| `cpu_threads_available_min`, `threads_selected`, `context_requested`, `context_selected`, `context_reduced`, `token_ceiling`, `warning`, `limit` | Detected and selected capacity, applied operator or warning ceiling, latched warning and first hard limit. A null token ceiling delegates to the existing bounded planner. |

All fields are required for a v1 report. Measurements and counts are unsigned integers or null where unavailable. Flags are booleans. Reject duplicate keys, extra fields, oversized reports and unknown labels. See [reference validation](witness.py) and [executable examples](resource_tests.py). Startup reason and Final retain priority over any local `limit`.

Admission reserves the larger of 256 MiB or 20 percent of RAM. When visible, apply the remaining cgroup high allowance and keep 256 MiB of Windows commit free. Choose the largest whole 256-position block within requested, training and memory constraints. For training windows below 256, allocation is padded to 256 and the planner enforces the smaller training limit. Charge the file, selected cache and working allowance. Recheck the optional RAM ceiling against model, context and compute buffers. CPU pins an empty device list and disables KQV and operation offload. A positive GPU request requires the first CUDA registry GPU, a valid memory sample, reserve of the larger of 512 MiB or 25 percent and measured model allocation on that device. Never retry on CPU.

Below 128 MiB remaining headroom, latch a warning. At admission also consider the projected charge and cap the context at 1024. At stage entry cap generation at 64 tokens or the lower explicit limit. Never expand an active window or replay a sampled turn. Check pressure at loader stages, before and after inference, and at tensor, prefill and generation checkpoints with 50 ms sampling throttling. This interval is not a real-time bound on blocking calls. Check CPU prefill cancellation and deadline inside kernel callbacks. A hard withdrawal latches `missing_sample`, `host_reserve`, `commit_reserve`, `cgroup_high`, `rss_ceiling`, `device_reserve`, `buffer_budget` or `allocation`. Otherwise the limit is `none`. A caught allocation failure or pressure stop cannot commit partial output. An interrupted process with uncertain retirement keeps its slot quarantined.

## Aggregate reservations

Each participating model child reserves a slot before weight loading, refreshes it at governor checkpoints and keeps it through settlement and worker teardown. Controllers retain the one-model rule. The pool is automatic across independent model children under one user with the same local registry. Separate user identities, different temporary mount namespaces, pre-B10 executables and arbitrary third-party workloads do not participate. The ordinary host reserve still applies. There is no shared model or extra control transport.

| Local setting | Semantics |
| --- | --- |
| `--pool-mib=N` | Optional aggregate host ceiling, positive uint32 MiB. |
| `--pool-vram-mib=N` | Optional aggregate device ceiling for an explicit GPU request, positive uint32 MiB. |
| `--pool-wait-ms=N` | Optional 1 through 5000 ms, inside the existing load deadline. Omission retains immediate refusal. |
| `--lease-ms=N` | 250 through 30000, default 30000. Maximum time between successful refreshes, independent of request and receipt deadlines. |

All settings come from the trusted launcher. Up to 16 active children share the smallest applicable nonzero ceiling, including for callers that omit a cap. A stricter request cannot evict a holder. A caller whose own host ceiling cannot cover its minimum model cost is refused before queuing. Access to the accounting table uses at most 50 nonblocking attempts separated by 2 ms. OS scheduling and I/O latency can add time.

B11 supports a separate line of up to 16 blocked model children. Call `nanshe-packet --describe-contention` and require `contract=nanshe.contention/1` before setting the new option. The response contains capacity, waiting and expired_waiters. It exposes neither conversation identifiers nor queue positions. A local queue ticket has no NSH2 control or receipt authority. Only the oldest unexpired waiter can attempt admission. A newcomer cannot bypass a live head, even if it could fit. Requests of different sizes can therefore block behind each other until admission, cancellation or deadline. Order starts at successful registration under the shared lock, independent of process creation time. B10 readers continue accounting for active charges but do not participate in queue ordering. Use matching B11 endpoints for FIFO admission.

Waiters release the transaction lock while waiting, recheck cancellation and load time, and poll at intervals up to 10 ms plus scheduling and transaction overhead. They hold no model allocation. A full queue or exhausted wait returns a startup refusal without a ticket on the wire. Pre-Hello disconnect or Stop uses startup-v1. After Accepted use NSH2 Cancel. Keep ram_reservation, device_budget, load_cancelled, load_deadline and telemetry_unknown distinct. Pressure during generation uses stop 9. A completed answer whose receipt cannot be confirmed must not enter history. Preserve the previous trusted pin. Never replay automatically.

The RAM charge is the larger of sampled process RSS and the pre-load RSS plus the larger of the planner reservation and the measured model, context and compute buffer sum. Retain the larger of the CUDA layer projection and measured device buffers. The child probes the existing first CUDA backend device and checks it again before weight allocation. Host and projected device charges are granted together. Verified PCI domain, bus, device and function separate GPU budgets even if process-local ordinals differ. An unknown identity shares every applicable GPU budget. B10 records are always treated as unknown. A change of device during loading is refused. Available host and device memory already reflect resident allocations. The admission check subtracts the pending portion of all live reservations from fresh headroom. Device admission runs before weights on a positive GPU request. Counters represent the latest checkpoint, not a synchronous hardware snapshot. A fallback to CPU is forbidden.

With multiple holders and less than 48 MiB of aggregate ceiling remaining after admission, latch a warning. At startup limit the new context to 1024 positions, shrinking further in 256-position steps only when needed to fit. At stage entry limit affected generation to 64 tokens or the lower caller limit. Never resize a live cache, lengthen a deadline or regenerate a partial answer. A later admission starts from the original policy. The 48 MiB margin is a conservative policy choice, independent of the 128 MiB host warning. Observed overruns remain charged during withdrawal. Sampled reservations cannot enforce a physical allocation cap between samples.

`nanshe-packet --describe-pool` returns the independent `nanshe.pool/1` object with slots, active, expired, rss_sample_bytes, ram_reserved_bytes, ram_cap_bytes, device_buffer_bytes, device_reserved_bytes and device_cap_bytes. The device fields summarize all buckets. The reported device cap is the smallest active explicit cap, so compare against individual device policy during admission. Zero cap means no explicit ceiling. Device buffer bytes are null without a device reservation. The object has no per-conversation identifiers or receipt authority. The closed `nanshe.resources/1` report and the NSH2 and SDP1 bytes are unchanged. Require this probe before relying on shared caps. A failed probe means unsupported or unavailable.

Kernel-held byte locks protect fixed records for active holders and waiting children in two private files. One transaction covers both. On Linux the private regular file lives under /tmp and requires open-file-description locks. Windows uses Local AppData, an owner-only DACL and non-inherited file handles. Never remove a registry while children may be running. Expiry invalidates the current lease and forbids further renewal or commit. A live expired holder remains charged until handle closure. The OS releases ownership after a crash. Unlocked residual records are ignored. No PID-based reclamation or forced worker termination. Peer controllers under the same account must be trusted. No protection is claimed against hostile same-user code or sudden OS exhaustion.

Use [sustained CPU scenarios](sustained_tests.py) for queue rotation, restart, pressure and receipt integrity. Use [pool tests](pool_tests.py) to exercise the cross-process admission barrier, held leases, crashes and stale receipts and [native vectors](PoolTests.cpp) for controlled budget boundaries. The numerical device cases simulate capacity. Run these tests with no other active model sessions.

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
ctest --test-dir ../packet-build -R '^sdp1\.(vectors|golden|service|resources|pool|controllers|sustained|lifecycle|controller.model_vccc)$' --output-on-failure
```

Expect the first answer to contain the previous fixture reply and the second to return `White willow is Salix alba [1].` with separate source metadata. Research requires a network-enabled build. The fixture uses a scripted hop only. A real model requires an explicit approved page or search gesture. Questions over 200 UTF-8 bytes are refused before acquisition. The existing fetcher, destination checks, TLS policy, DPM1 and DPR1 remain in force.

With llama.cpp enabled, conformance generates small untrained Granite and Qwen2-format files locally and exercises CPU prefill, sampling, EOG, refusal and limited decode. The synthetic answer is `Z`. The Qwen2-format file tests the Qwen4 profile path. Production model quality, GPU execution, live HTTPS and Windows behaviour require their own evidence.

Set `VCCC_CLIENT_ROOT` to a compatible read-only checkout for the optional model pairing test. With llama.cpp enabled, `sdp1.controller.model_vccc` exercises the real non-fixture client journal over the Linux process adapter. Both synthetic profiles complete a turn, withhold a partial answer from history, and complete another turn after restart. The Windows equivalents are `sdp1.windows.startup` and `sdp1.windows.model_vccc`. Run them on Windows for native evidence.
