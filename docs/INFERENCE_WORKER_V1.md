# InferenceWorker v1 - single-owner, model-free lifecycle

Status: source candidate, 16 December 2026 (Brisbane).
No native ERIDU MSVC execution of this new source has yet been observed.

## Distinct responsibilities

- `InferenceDispatchQueue`: bounded admission and pending cancellation.
- `InferenceWorker`: exclusively owns one `IEngine` by `std::unique_ptr`,
  one worker thread, and a bounded number of outstanding result promises.
- `ConversationHistory`: remains a separate, model-free, bounded history
  object. It is NOT wired into this worker.
- The current one-shot Granite-over-Windows-named-pipe experiment remains
  unchanged; **no persistent listener** is created by this checkpoint.

## Worker contract

The constructor requires a nonnull `std::unique_ptr<IEngine>` and takes
ownership. Only its dedicated worker thread invokes the engine's
`predict_next_sequence` method. The owner must not separately call that
engine while it is owned by the worker, and must not call `stop_and_join`
from the worker thread.

`submit(prompt)` returns admission status, a unique job ID and a
`std::shared_future<Result>` for accepted jobs. Every accepted job must
eventually yield a `Completed`, `Failed`, or `Cancelled` result.
Backend exceptions are converted into `Failed` with an empty body;
exception text is never sent to callers. An API that signals failure by
returning a string (for example `Error: ...`) requires a typed adapter
in a future integration; this generic worker cannot infer failure from
arbitrary model output.

The worker holds up to the configured `max_pending + 1` unresolved
promises (maximum 65), limits in-queue prompts to 1024 bytes (or less),
and serializes engine execution. Result futures can outlive the worker.
Cancellation of **pending** IDs resolves the corresponding ticket as
`Cancelled`. It does not interrupt an active engine call.

`request_stop(Drain)` rejects new submissions, completes admitted
pending work in order, and then exits. `request_stop(DiscardPending)`
drops queued work, allows an active request to finish, then resolves
remaining queued tickets as cancelled. `stop_and_join` waits for the
worker thread to return before destroying the engine; the destructor
uses DiscardPending and joins as well. The owner must serialize calls
to `stop_and_join`/destruction; concurrent joins are unsupported.
An unresolved queued ticket after a DiscardPending request may remain
pending until the active decode completes and the worker exits.

## Important safety boundary

**No model inference timeout or cancellation is implemented.** An
`IEngine::predict_next_sequence` call can block indefinitely, which
means `stop_and_join` and destruction can block indefinitely. No
detached worker, forceful thread kill, or premature model destruction
is attempted. The earlier OpenBSD daemon's blocking accept-plus-decode
and unsafe lifecycle must not be revived as a permanent listener.

The queue admission limit and client response-header deadline are NOT
boundaries on actual model execution. Thread serialization inside
`InferenceWorker` does not make other references to an engine thread
safe. The worker has no session IDs, tool permissions, model lifecycle
preflight, token-level budget, persistent transcript or network endpoint.

## Reproducibility and acceptance

The sixteen model-free `nanshe.worker.*` CTests verify:
null engine rejection, one result, FIFO, exception sanitization,
invalid prompt rejection, backpressure, pending-only cancellation,
discard/drain shutdown, engine destruction, empty stop, in-flight
join safety, continued operation after failure, retained result
future, queued cancellation on destruction, and invalid queue bounds.

They passed locally with g++ C++17, `-Wall -Wextra -Wpedantic -Werror`
and `-pthread`. The three exact published source/test Git blob IDs
match the local compiled copies. This local gate does NOT substitute
for the owner's ERIDU MSVC full native test run.

Expected test count: **92 CPU model CTests** (prior accepted 76 + 16);
89 normal Windows no-model CTests. The unchanged `sync-model` CMD
workflow compiles and runs all registered model CTests. Next ERIDU
action:

```bat
call scripts\windows\nanshe.bat sync-model
```

No GGUF inference, service installation, CUDA setup, agent tool access,
Git clean/reset, PR merge or cloud expenditure is part of this gate.
