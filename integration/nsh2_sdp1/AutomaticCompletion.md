# NSH2 resident automatic completion B01

See [resident long-form limits](LongForm.md) for the opt-in policy.
## Application contract

Use the existing VCCC startup plan with tokens equal to zero for automatic mode. Service-v1 omits the token argument in that case. Do not serialize an explicit --tokens=0 to the endpoint. The Python resident operator accepts --tokens 0 and translates it to omission. No new message, capability, model reload, network request or continuation round trip.

For automatic resident QuickChat only, the grant is up to 1024 accepted tokens in one generation. The initial slice and continuation step are 384, with at most two continuations in the same KV state. The last slice stops at the actual remaining grant. Equal slices retain the repeated-output check. Input is measured after formatting, including admitted history. Capacity is the smallest of runtime, policy (2048) and known training contexts. Subtract prompt and the 16-position guard, refusing if no room remains. Bound output by this room, the grant, the planner hard ceiling, continuation reach and any positive resource ceiling. A governor warning still limits the grant to 64 or less. For the observed 596/2048 input, 1436 positions remain after the guard, so the healthy grant is 1024.

Explicit positive settings remain upper bounds, not target lengths. They retain the pre-existing intent table (QuickChat up to 256, including when an explicit ceiling is higher). Other intent grants, nonresident and embedded paths are unchanged. Automatic mode never increases the context allocation, scheduling priority, byte limit or time budget. The original 60-second QuickChat grant, governed CPU prefill credit and outer deadline still apply. A slow response can expire before all tokens are used.

Where stderr is captured, NSH2 automatic QuickChat records the resource cap (0 means no extra cap) and engine plan with input, context, available positions, first, step and total. Resource telemetry is not the measured answer length. Use correlated Final counters. EOG is sampled but not accepted as output.

## VCCC settlement

Keep the existing typed Final and receipt checks. Only publish a completed, verified, acknowledged transaction to its originating history. Outcome 2 with stop 4 is incomplete at token limit. Acknowledgement alone never turns it into a completed assistant message. Preserve draft text separately, mark it incomplete and retain the prior pin. Distinguish context (5), bytes (6), deadline (7), cancellation (8) and pressure (9). Do not retry automatically. On user Retry, submit the original prompt under a fresh request and correlation after settlement. Continue needs explicit user-supplied bounded context because a partial draft is absent from committed history. Never replay the old receipt. Keep source selection, navigation and Stop tied to the original session.

## Developer witness

From the product root run python -B integration/nsh2_sdp1/auto_completion.py PATH_TO_NANSHE_PACKET against a llama.cpp CPU build. The existing resident CTest includes this witness. Generated GGUF weights are deterministic test data. The Qwen4 profile uses a tiny Qwen2 fixture here, not trained ERIDU weights. The tests measure greedy sampling, EOG, streaming, two acknowledged commits, rejection of duplicate requests, explicit and automatic truncation, cancellation and recovery. They do not demonstrate factual accuracy, actual research or native GPU performance.
