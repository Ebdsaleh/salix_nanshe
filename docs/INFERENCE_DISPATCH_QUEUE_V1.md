# InferenceDispatchQueue v1 - model-free bounded admission contract

Status: source candidate, 15 December 2026. Native Windows MSVC validation pending.
The separately tested ConversationHistory component already passed 59/59
Windows CPU model CTests at its earlier source SHA.

## Role and limits

This component owns a queue of **admitted jobs**, not the model, worker
thread, Windows pipe, conversation history, KV cache or any privileged tool.

- Default capacity: eight **pending** jobs, with a hard configuration cap
  of 64; at most **one in-flight** job may be acquired at a time.
- A prompt is 1..1024 bytes, cannot contain an embedded NUL. UTF-8
  decoding and content safety are the upstream coordinator's duty,
  not the dispatch queue's. No prompt is sent to a model here.
- Accepted IDs increase monotonically and are not silently reused.
- A full pending queue returns Full and does not discard an accepted job.
  Stopped queues return Closed; invalid payloads return Invalid.
- wait_next returns Acquired, Busy, TimedOut or Stopped; waits are bounded
  to 0..30000 ms; invalid timeouts fail without blocking.
- finish(id) requires the active job ID and releases exactly that owner.
  A second job cannot be acquired until the active job is finished.
- cancel_pending(id) may remove only a waiting job, never one being decoded.
- request_stop(Drain) rejects new jobs but retains accepted pending jobs
  for ordered processing. request_stop(DiscardPending) rejects new jobs
  and deletes only pending jobs; it **never** interrupts an active decode.
  Discard cannot be downgraded to Drain. Worker wakeup is signalled.
- wait_idle_for(timeout) waits only for the queue to become idle,
  not for any external llama.cpp engine lifecycle; deadline bounded.
- Producer submission, queue removal and stop-state transitions are
  synchronized by a mutex and condition_variable. This does NOT make
  the inference engine or ConversationHistory thread-safe.

## Architectural boundary

The old OpenBSD daemon used an indefinitely blocking event loop and
performed model generation within the accept path. This admission
primitive is deliberately separate. It does not spin up an accept loop,
hold model pointers, spawn a worker thread, implement cancellation of
in-flight compute, or maintain chat history. The next coordinator must
own the worker lifetime and define how engine errors propagate to
clients, how accepted jobs finish, how sessions map to histories,
and what happens when a client disconnects during decode.

A caller using the queue is responsible for completing an acquired job
even on engine failure; a queue that has an unfinished active ID cannot
be considered fully idle. This is intentional: silent model destruction
would be unsafe. A 30-second queue-wait bound is NOT a deadline on
actual model execution. Explicitly distinguish admission cancellation
from inference cancellation and eventual Windows service stop semantics.

## Tests and reproducibility

17 deterministic C++17 contract cases in the existing portable core
suite under nanshe.dispatch.*: one_job, fifo, capacity, timeout,
invalid_prompt, stop_drain, stop_discard, stop_escalate, cancel_pending,
single_inflight, wrong_completion, wake_on_submit, wake_on_stop,
inflight_survives_stop, wait_idle, concurrent_submit, invalid_limits.
Each CTest has a 10-second process timeout.

Locally on Linux the exact source files were compiled with g++ C++17
-Wall -Wextra -Wpedantic -Werror -pthread; all 17 cases PASSED.
Exact Git blob identities of the three published files were verified
against the locally compiled counterparts. This is NOT an ERIDU MSVC
acceptance gate. Portable CMake wires Threads::Threads for the core
mutex/condition-variable usage. Expected new Windows test counts:
73 ordinary, 76 optional CPU-model (prior accepted 59 plus 17).

Operator: run ONLY the existing guarded
`call scripts\windows\nanshe.bat sync-model` after updating source;
require actual MSVC build and 76/76 CTests before promotion.
No GGUF is required by these tests, and no automatic model loading,
persistent listener, GPU setup, service install or agent tools occur.
