# Salix Nanshe

Experimental C++17 local inference service and planned local-first chatbot/agent network.

**Portability checkpoint (2026-12-15):** The existing model-serving daemon and CLI are OpenBSD-specific. The portable core, framing, Windows named-pipe library, and two additional regressions passed **28/28 native MSVC CTests** on ERIDU at source `44de664`. ERIDU subsequently verified **31/31 native CTests** at `2072eb4`, including three real two-process smoke tests. The next candidate adds a separate, opt-in **CPU-only llama.cpp/GGUF single-turn probe**. It is NOT yet built or exercised on Windows. This is **not yet a working Windows chatbot, daemon or GPU inference build**.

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

ERIDU native core validation at `f1085a0` is GREEN: CMake configure/build and 8/8 CTests, zero failures. ERIDU native CMake/configure, MSVC build (6 Ninja steps) and **28/28 CTests** PASSED on `44de664`, zero failures. ERIDU also configured and built the DEV console executables and passed 31/31 CTests at `2072eb4`. Only the opt-in model probe remains unverified and is not part of this normal build. Portable simulation or Linux tests cannot replace that gate. `NANSHE_BUILD_RUNTIME=ON` is currently supported only on OpenBSD, where the vendor's `llama` CMake target is linked to the original daemon; Windows deliberately fails configuration if this is requested. The user-supplied model/llama inference path has not been validated by this checkpoint. CUDA/RTX work and agent orchestration are subsequent milestones.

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

**This is the first opt-in llama.cpp build.** It does not run under `nanshe full`,
does not download a model, does not use CUDA and does not start a service.
For an isolated CPU build and its CTests on ERIDU use:

```bat
call scripts\windows\nanshe.bat model-full
```

The model build is separate: `out\win-x64-Debug-llama`. It should register
**32 CTests** on Windows (31 existing + `nanshe.llama.unavailable_model`).
The extra test exercises error behavior without loading any model; it cannot
prove that a valid GGUF loads or produces correct completions. It also
compiles the pinned vendored llama.cpp source in CPU-only mode. Model build
source has not yet passed MSVC compilation.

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
