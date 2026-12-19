# OpenBSD listener lessons and Windows model-loopback boundary

Status: architecture review, 2026-12-15. No historical crash root cause has
been established. Do not substitute hypotheses for an OpenBSD crash log.

## What the OpenBSD implementation actually does

The current `src/platform/openbsd/OpenBSD_Daemon.cpp` is a single-thread
`kqueue` Unix-domain socket loop. It owns a raw non-owning `IEngine*`,
accepts one client, reads the magic header and then a prompt, executes model
generation **inside the connection callback**, writes the response and closes
the descriptor. Significant problems visible in source:

- `start_event_loop()` blocks in `kevent(..., timeout=nullptr)` inside
  `while (true)` and has no stop-state or wakeup path. `stop_service()`
  cannot coordinate an orderly exit from that loop.
- Client requests are processed serially in the event loop. A slow socket
  operation or model decode prevents accepting further connections.
- `read()` and `write()` calls are assumed to complete entire messages;
  short reads/writes, timeouts, framing and unresponsive peers are not
  handled correctly.
- There is no explicit queue with capacity/backpressure, inference ownership
  boundary, in-flight cancellation or service-level model lifetime contract.
- The OpenBSD code does not implement a per-conversation message history.
  The older llama.cpp engine reused decode context between requests without
  a clearly enforced per-session KV-cache policy.

These findings alone **do not prove which failure happened historically**.
The reported inability to hold conversation beyond a couple of messages
could involve prompt history, model state or transport; actual crash cause
requires the original logs/core dumps if available. Never label a hypothesis
an established root cause.

## Keep the following responsibilities separate

1. **Listener/transport:** accept and validate a framed request, enforce
   limits, authenticate where required and deliver a reply. It must not
   own session history or run model decode in the acceptance event loop.
2. **Inference worker:** sole owner of the llama.cpp model/context; process
   one bounded job at a time (until concurrent contexts are separately
   designed), define error and cancellation semantics, shut down cleanly.
3. **Conversation coordinator:** explicit session ID, bounded turn history,
   history-to-prompt formatting, context-budget trimming and persistence
   policy. KV-cache is an optimization and cannot replace conversation
   semantics.
4. **Lifecycle controller:** start, readiness, stop, in-flight drain or
   cancellation, resource teardown, diagnostics and failure isolation.
5. **Tool broker (future only):** explicit allowlists, authorization, human
   control and independent audit. No automatic tool execution is enabled.

## The new Windows candidate is NOT a persistent listener

The `nanshe-model-loopback` candidate is opt-in: it loads a GGUF once,
starts `NamedPipeServer::serve_once` on a single local thread, sends
**one** request from the same process through a uniquely named Windows pipe,
checks the result, joins the server thread and returns. It has no service
registration, no open listener after process exit, no history, no agent
actions and no TCP endpoint.

The named-pipe library has finite connect and transfer deadlines. Its
normal 5-second response-header deadline can optionally be extended up to
120 seconds for CPU model work. **That does not bound llama.cpp generation**:
the engine has no cancellation deadline yet, and `future.get()` waits for
the inference thread to finish even if the client times out. The one-shot
pilot is therefore for controlled local testing only, not an unattended
service. Do not use it for sensitive prompts or agent commands.

The existing `nanshe-dev-server` remains a **separate fake echo engine**;
do not silently swap it to a real model.

## Current acceptance and next gates

Last owner-native accepted source: `3de4aeb` on Windows ERIDU, 43/43
CPU-model CTests PASS and one genuine Granite 3.3 single-turn chat response.
The current one-shot model-loopback source is a **new unverified candidate**.

The source now registers three extra Windows named-pipe timeout tests and
one model-only unavailable-model bridge test. Expected:
- no-model Windows build: 44 CTests (previous 41 plus three timeout tests);
- opt-in model build: 47 CTests (previous 43 plus three timeout tests and one
  model-loopback unavailable-model contract).

Before any new live loopback invocation, run native MSVC configure/build
and the full 47-case CTest gate. Once that passes, the user can explicitly
run the one-shot local Granite loopback and preserve the original output.
This is **NOT** validation of multi-turn chat or listener lifecycle.

Persistent service development is deferred until a separate design review
specifies worker ownership, queue limits, session boundaries, cancellation,
stop wakeup and backpressure. Future tests must cover two-turn and three-turn
context, disconnect during inference, stalled clients, concurrent requests,
shutdown while busy and model-failure cleanup. No unbounded `while(true)`
accept/decode coupling is permitted.

## History v1 checkpoint (not a listener)

A distinct `ConversationHistory` pure-core component now models
alternating, bounded user/assistant messages with atomic append semantics
and complete-pair eviction. It is not wired to OpenBSD `kqueue`, the
Windows pipe, or llama.cpp's KV cache. Review the separate
[portable contract](CONVERSATION_HISTORY_V1.md) before designing a
multi-turn coordinator, and require a native 59-case CPU-model test gate
at the current source revision.

## Model-free admission queue candidate

The independent `InferenceDispatchQueue` source adds a bounded,
mutex-protected admission queue, one in-flight lease, bounded waits,
backpressure and drain/discard stop semantics. This is NOT a running
inference worker and cannot interrupt a live llama.cpp decode; ownership
and cooperative cancellation must be implemented and validated
separately before any persistent Windows listener is promoted.
See [dispatch queue contract](INFERENCE_DISPATCH_QUEUE_V1.md).

## Engine lifetime gate (source candidate)

The pure-core `InferenceWorker` transfers exclusive `IEngine`
ownership to one decode thread and joins that thread before engine
destruction. It cannot interrupt an in-flight engine call, and
does not enable persistent listening, session history or agents.
See [worker lifecycle contract](INFERENCE_WORKER_V1.md).
