# Salix Nanshe

**Adaptive inference (22 December 2026, `test`):** typed, truthful generation outcomes
(model end-of-generation vs token budget, context, deadline, cancel, pressure). Full answers
are delivered while history replays a bounded excerpt. Each turn gets a deterministic planner
and resource governor (capacity is not permission). The CLI runs bounded same-turn
continuation, and a staged NSH2 v2 integrity codec exists (NSH1 v1 unchanged; not activated).
See [Adaptive inference v1](docs/ADAPTIVE_INFERENCE_V1.md).

Status:

- **VERIFIED (Linux):** the portable gate.
- **Real llama.cpp continuation:** proven with SIMULATED (synthetic) weights.
- **PENDING OWNER NATIVE:** Windows, real models and CUDA.

**Runtime-first online research milestone (22 December 2026, M01, `test`):** opt-in,
default-OFFLINE web research for the local model. Explicit `/search`, `/open`, `/read` and
`/ask` commands go through Salix DataPacket (DPM1 manifest → attested HTTPS fetch → DPR1
journal → SDP1 PassiveText). The fetch checks public DNS on every hop, dials only the pinned
address, verifies the TLS chain and host name, follows checked redirects, and enforces byte,
time and cancellation limits. Answers are grounded, bounded and cited by the existing
Granite/Qwen engine. New portable CLI: `nanshe-research`. chat-tools `/web` uses the same lane
when built with `-DNANSHE_ENABLE_NET=ON` (default OFF on Windows). See
[Online research v1](docs/ONLINE_RESEARCH_V1.md).

Status:

- **Linux VERIFIED:** 645/645 registered CTests (643 passed, 2 pre-existing deferred skips),
  including a real OpenSSL loopback TLS suite.
- **Real llama.cpp smoke:** run with SIMULATED (synthetic) weights only.
- **PENDING OWNER NATIVE:** live internet, real Granite/Qwen weights, CUDA and the WinHTTP
  adapter on ERIDU.

**Latest development direction (17 December 2026):** the existing
`test` branch now carries an **opt-in CUDA acceleration source candidate**.
See [CUDA Acceleration V1](docs/CUDA_ACCELERATION_V1.md) for private per-user
toolkit selection, SM75 build isolation, bounded GPU layers, VCCC managed
pipe interoperability and the consolidated real-model validation gate.
The latest owner-accepted CPU baseline is **141/141 CTests at
`fe263bad28c2d5bf3509dfcb9257a42f746734f0`**. Subsequent CUDA
commits require their own CPU and NVIDIA-native checks; no GPU success is
claimed here. The older chronology below is retained as historical context.

Experimental C++17 local inference service and planned local-first chatbot/agent network.

**Private Granite/Qwen configuration recovery (18 December 2026):**
Nanshe's model acceptance runner now supports independent per-user GGUF
settings and explicit read-only import from saved VCCC profiles.
See [private model profiles](docs/PRIVATE_MODEL_PROFILES.md).
The existing `set-model`/active model and CPU/CUDA build targets are
preserved. New exact-SHA ERIDU native validation is still required.

**New, separate DataPacket foundation (18 December 2026):** the `test`
branch includes portable, passive `SDP1` packet framing, `DPM1` manifests,
a bounded `DPR1` admission/audit journal, quarantine/scanner interfaces
and a separate Win32 quarantine/AMSI adapter. See
[DataPacket v1](docs/DATAPACKET_V1.md). A source-blob-verified isolated
GCC and Clang sanitizer subset has passed **68/68 portable tests** in each
configuration; full ERIDU Windows, CPU/CUDA and Win32 adapter validation
remain pending for this NEW source. **No unrestricted live downloader exists.**
Existing NSH1, CUDA and inference code has not been modified.

**Windows status (2026-12-16):** ERIDU accepted **137/137 CPU-model CTests**
at `fd65c17`. A supervised five-turn Granite demo completed all 5 real
inference calls, but its functional gate was **RED**: repository search
selected a documentation mention instead of the constructor's C++ definition.
A separate two-process checkpoint demonstration was **GREEN**: the explicitly
saved synthetic value was restored and recalled. Source-ranking remediation
after `fd65c17` remains pending native validation.
No production daemon, autonomous tool grants, automatic disk memory,
general web search, in-flight decode cancellation or independent security
acceptance is claimed.

## ERIDU / Windows x64 Developer CMD

Clone or switch to the `test` branch to use the current Windows work-in-progress. From the checkout:

```bat
call scripts\windows\prepare-nanshe.bat
call scripts\windows\nanshe.bat doctor
call scripts\windows\nanshe.bat status
call scripts\windows\nanshe.bat full
```

`full` performs CMake configure, portable-core build, and registered CTests; **it does not pull**. It uses `out\win-x64-Debug` by default and does not touch the tracked historical Linux `build\` directory. CTest with zero registrations is a failure, not green. Switch configurations with `NANSHE_CONFIG` and a corresponding `NANSHE_BUILD` path. For details see [Windows tooling](scripts/windows/README.md).

```bat
call scripts\windows\install-eridu-tooling.bat
```

Optional installation copies the canonical preparer and runner to `C:\Tools\scripts` only if there is no differing existing file; nothing is overwritten silently.

## Native CMake

```bat
cmake -S . -B out\win-x64-Debug -G Ninja -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DNANSHE_BUILD_RUNTIME=OFF
cmake --build out\win-x64-Debug --parallel 4
ctest --test-dir out\win-x64-Debug --output-on-failure
```

Historical gates were 31/31 (`2072eb4`) and 32/32 (`82920d7`); the latest accepted ERIDU gate is **137/137 at `fd65c17`**. That same owner transcript includes a 20-turn real Granite replay and a read-only local text demonstration. Newer source changes still require their own native gate; portable simulation cannot replace it. `NANSHE_BUILD_RUNTIME=ON` is currently supported only on OpenBSD, where the vendor's `llama` CMake target is linked to the original daemon; Windows deliberately fails configuration if this is requested. The user-supplied model/llama inference path has not been validated by this checkpoint. CUDA/RTX work and agent orchestration are subsequent milestones.

## Architecture

- `src/core/IEngine.h` - platform-neutral engine interface.
- `src/core/PromptRequestProcessor.*` - bounded prompt validation and engine dispatch (no sockets or model).
- `src/platform/openbsd` and `src/daemon` - existing OpenBSD event-loop implementation.
- `src/engine/llama` - experimental llama.cpp adapter.
- `src/transport/FrameProtocol.*` - versioned, size-bounded, little-endian 12-byte framing.
- `src/platform/windows/WindowsNamedPipeTransport.*` - one-shot local Windows named pipe, explicit current-user DACL and remote-client rejection. Library and tests only; not a Windows service or public interface.
- `tests` - 8 core + 12 portable wire-frame + 8 Windows named-pipe integration + 3 two-process smoke CTests (31 native-PASS at `2072eb4`).
- `nanshe-dev-server` and `nanshe-win-client` - Windows console demonstrator using a **fake echo engine**, not a real language model.

No TCP listener, autonomous tool execution, persistent memory, public internet exposure or VPS provisioning is introduced by this checkpoint. The named-pipe prototype is current-user-only but not yet production security-audited. It is vulnerable to same-user peer impersonation and has no agent permissions or session authentication; do not use it to transmit secrets or expose sensitive tools. Private owner handoffs and instructions live in the **private** VirtualCompany repository, not here.

Framing and named-pipe details: [Windows transport protocol](docs/WINDOWS_TRANSPORT_V1.md).

## Manual local demonstration (after native full gate)

**This is an intentionally fake echo server, not AI inference or a Windows Service.** Run it only in a local development session. Open two VS2022 x64 Developer Command Prompts in the Nanshe checkout. In CMD 1:

```bat
call scripts\windows\nanshe.bat demo
```

In CMD 2:

```bat
call scripts\windows\nanshe.bat client
```

Type `hello` and expect `DEV ECHO (NOT AI): hello`. Type `exit` in the client; press Ctrl+C in the server CMD to stop. Do not use this for secrets or privileged agent tools. The actual DEV executables and three one-shot two-process smoke checks passed at `2072eb4` (31/31). Manual interactive Ctrl+C shutdown remains unverified.

For automated smoke coverage, the server supports `--once --pipe LOCAL_PIPE_NAME` and the client supports `--prompt TEXT --pipe LOCAL_PIPE_NAME`. These are development-only switches; the CTest harness starts and cleans both separate processes with finite deadlines. It checks an ordinary echo, an empty-prompt error, and UTF-8 round-trip. The process tests do not demonstrate GGUF inference.

## Optional local model probe (new candidate; not yet Windows-validated)

**The CPU llama.cpp compiler and raw-model runtime baselines are accepted.** It does not run under `nanshe full`,
does not download a model, does not use CUDA and does not start a service.
For an isolated CPU build and its CTests on ERIDU use:

```bat
call scripts\windows\nanshe.bat model-full
```

The model build is separate: `out\win-x64-Debug-llama`. It should register
**43 CTests** on Windows for the NEW candidate (31 established + 10 pure Granite formatting + the no-model test + a pinned-template equivalence test).
The extra test exercises error behavior without loading any model; it cannot
prove that a valid GGUF loads or produces correct completions. It also
compiles the pinned vendored llama.cpp source in CPU-only mode. The prior `82920d7` CPU model build passed MSVC and 32/32 CTests; **the new 43-test chat-format candidate has not yet been validated**.

Only after the build is validated, use an **owner-supplied local GGUF**:

```bat
call scripts\windows\nanshe.bat model-probe "C:\Models\your-model.gguf" "Hello"
```

The probe enforces a 1024-byte input limit, 2048-token context and at most
128 generated tokens. It clears KV memory between requests and currently
uses greedy raw continuation, **not a chat template**. Model-backed quality,
GPU fallback, chat sessions and tool execution are subsequent gates. Do not
treat raw completion as the finished chatbot or agent network. No cloud
spending or privileged operations.

## Granite 3.3 text-only instruction mode (development candidate)

The previous `model-probe` command remains an unmodified raw-completion
path. A separate opt-in `model-chat` command uses the user-provided local
Granite 3.3 2B GGUF with a **fixed explicit system message** and one user
turn. It verifies the model identifies as architecture `granite` and basename
`granite-3.3`, validates the GGUF has Granite role delimiters, and checks
its fixed no-tools encoding byte-for-byte against the **pinned llama.cpp
`granite` formatter**. It will report an error on an unsupported model or
unexpected profile. Input control token markers are deliberately rejected
because the formatted prompt must tokenize real special tokens.

The optional model build must first pass **43/43 native CTests**. The separate
normal no-model build should register **41**. After the model gate, run:

```bat
call scripts\windows\nanshe.bat model-chat "C:\path\to\trusted-granite-3.3.gguf" "Hello, please introduce yourself."
```

This is CPU-only single-turn text chat: **no arbitrary Jinja**, no tool calls,
no documents/citations/reasoning controls, no conversation state, no streaming,
and no Windows model-backed daemon. The source of truth for this narrow profile
is [the Granite 3.3 text-chat contract](docs/GRANITE33_TEXT_CHAT.md).

## First real model-over-pipe pilot (source candidate)

The last accepted native source `3de4aeb` passed 43/43 model CTests and one
actual Granite text-only chat completion. The new candidate adds three
response-timeout transport regression cases and a separate, opt-in
`nanshe-model-loopback` executable that sends one Granite request through a
real local Windows named pipe on a single background thread, then exits.
This does not create persistent conversational memory or a Windows service.
The normal build should register **44** tests; the CPU model build should
register **47**. No new MSVC test or live model-over-pipe proof is claimed.

The OpenBSD daemon's indefinite event loop, blocking inference on the
acceptance thread, lack of full read/write framing and missing conversation
history are separate architectural risks, not a demonstrated crash cause.
See [listener lessons](docs/OPENBSD_LISTENER_LESSONS.md). We will **not**
revive an always-listening stateful daemon until lifecycle, worker ownership,
cancellation and bounded history are explicitly designed and tested.

## ERIDU one-command update and full CPU test run

```bat
call scripts\windows\nanshe.bat sync-model
```

After this launcher version has been pulled **once**, the `sync-model`
command safely fast-forwards the clean checkout, displays the exact HEAD,
re-prepares the environment, executes the existing `model-full` opt-in CPU
build and all registered CTests, and reports final Git status. It never
starts a model, permanent listener or agent service. `full` and
`model-full` remain pull-free for controlled repeated tests.

ERIDU owner-native evidence at `1eeddae` confirms the CPU model build
and **47/47 CTests** PASS. This covers the three additional response-timeout
tests and the model-loopback unavailable-model seam; a real GGUF-over-pipe
exchange has **not** been performed yet. The `sync-model` shortcut must
be separately native-checked. See [Windows tooling](scripts/windows/README.md)
and [OpenBSD listener lessons](docs/OPENBSD_LISTENER_LESSONS.md).

## Private local model selection

Use `nanshe.bat set-model "FULL_LOCAL_PATH_TO_MODEL.gguf"` once on the
operator's Windows account. The resolved active model is recorded under
`%LOCALAPPDATA%\SalixNanshe`, **not tracked by Git**. After that,
`nanshe.bat model-loopback active_model` runs exactly one locally
supervised Windows pipe exchange. Explicit `NANSHE_MODEL` overrides the
private file. No model path is baked into this public repository.
See [Windows tooling](scripts/windows/README.md) for configuration and
privacy restrictions. `sync-model` continues to run the complete
CPU build and CTests without loading a GGUF.

## Next architecture gate - bounded model-free history

A source-only C++17 `ConversationHistory` primitive now stores
alternating user/assistant messages with strict byte/turn caps, oldest
**complete-pair** eviction, UTF-8 validation, and transactional failure.
It does **not** connect to the working one-shot Granite-over-Windows-pipe
probe, model KV cache, or a persistent listener. Twelve portable
`nanshe.history.*` regression CTests are registered in the existing core
suite; see [history contract](docs/CONVERSATION_HISTORY_V1.md).

The accepted native CPU baseline is **47/47** at source `b61b66c`,
and one real local `active_model` pipe request succeeded at `7d5fc90`.
The new candidate expects **59/59 CPU model CTests**; its compiled result
on ERIDU is not yet known. To validate it, use the established guarded
`call scripts\windows\nanshe.bat sync-model` workflow. No additional
model download, listener launch or agent permissions are needed.

## Model-free dispatch queue candidate

A new portable `InferenceDispatchQueue` models bounded job admission,
FIFO ordering, one in-flight job, explicit backpressure, finite waits,
queued-job cancellation and drain/discard shutdown. It does not own a
model, inference thread, history, service or Windows listener. Seventeen
new `nanshe.dispatch.*` CTests join the existing core suite. The last
owner-native baseline is **59/59 CTests GREEN**; the new optional CPU
candidate expects **76**, still requiring MSVC validation. See
[dispatch queue contract](docs/INFERENCE_DISPATCH_QUEUE_V1.md).

## Worker lifetime ownership candidate (model-free)

The new C++17 `InferenceWorker` accepts exclusive engine ownership,
runs exactly one decode thread, resolves bounded completion futures,
sanitizes exceptions, and joins before engine destruction. Sixteen
independent `nanshe.worker.*` CTests join the existing suite.
**Active inference cannot be cancelled yet**: stop/join can block
until the engine naturally returns. No listener or real GGUF worker
is wired in this checkpoint.

The previously accepted source `e22dbb1` passed **76/76 native CPU
CTests**. This worker candidate expects **92**, pending ERIDU MSVC.
See [worker lifecycle contract](docs/INFERENCE_WORKER_V1.md).

## Automatically grouped native evidence

`call scripts\windows\nanshe.bat sync-model` now groups its CMD
transcript and generated CTest logs under one unique run ID, verifies a
ZIP, and publishes **Desktop/console_output.txt** plus
**Desktop/Nanshe_Evidence.zip**. Previous run ZIPs remain immutable.
This includes RED runs; no GGUF model is launched. Old ungrouped
`nanshe-ctest-*.txt` logs can be explicitly archived and organized
with `nanshe.bat archive-legacy`. See
[Windows evidence workflow](docs/NANSHE_EVIDENCE_WORKFLOW.md).

The current source introduces one archive contract CTest in addition
to the 16 model-free worker tests. The last owner-native CPU result
is 76/76; **93 CPU CTests are expected**, pending ERIDU validation.


## Supervised CPU-only multi-turn Granite console (source candidate)

After the owner-native 105/105 CPU CTests PASS at 2337c798, the test
branch adds a bounded multi-turn Granite conversation and a one-worker
interactive console. This newer source is **not yet MSVC-accepted**, and no
20–30-turn model-backed demonstration has been observed at its revision.
The earlier single-turn GGUF probe and Windows pipe loopback are unchanged.

Native validation: call scripts\windows\nanshe.bat sync-model
Then run: call scripts\windows\nanshe.bat model-conversation active_model
(or provide a trusted explicit GGUF path).

Type successive single-line prompts and /exit to stop. Only one local
in-memory conversation is supported; the last four completed pairs are
bounded, replayed as correct Granite user/assistant turns and cleared
from KV between generations. If the model's 2048-token context is too
small, oldest complete pairs are omitted from the temporary prompt.
Generation errors restore the previous history rather than keeping an
orphan user turn. No disk memory, external tools, VCCC integration, model
download, service, network listener or active decode cancellation exists
yet. Strict '<' text refusal remains in this development profile.
See docs/GRANITE_CONVERSATION_DEMO_V1.md for exact evidence requirements.


## Private automated Granite chat relay (new candidate)

An opt-in foreground replay processes 1–30 private operator prompts
without writing them into public Git. After native sync-model validation:

    call scripts\windows\nanshe.bat model-conversation active_model --replay "C:\PRIVATE\prompts.txt"

Each UTF-8 line supplies one turn; an optional trailing /exit ends input.
One CPU model remains loaded. Per-turn outcome, fixed failure category and
elapsed milliseconds are displayed, followed by a completed/failed count.
Exit 5 means at least one request failed. This is actual model smoke/quality
evidence when run, not proof of semantically correct answers or 30-turn
long-term recall. See docs/CONVERSATION_REPLAY_V1.md.

## Interactive grounded conversation — native candidate

After build, launch in x64 Developer CMD:

    call scripts\windows\nanshe.bat chat-tools active_model "%CD%"

Use ordinary conversation, explicit `/file`, `/repo`, `/github`
and `/web` source-backed questions, or `/where SYMBOL` for an exact,
deterministic source location **without spending Granite tokens**.
`/exit` terminates the foreground session. The five-turn supervised
`chat-tools-demo` requires ordinary chat plus four grounded source
classes. The previous demo's wrong documentation-first repository
match is under source-first remediation; current candidate is native
pending. An optional operator-selected private directory enables
`/save ID` and explicit `chat-tools-resume`; checkpoints contain
unencrypted conversation text, never auto-save, and are not a service.
