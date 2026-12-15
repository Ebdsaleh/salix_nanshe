# Salix Nanshe

Experimental C++17 local inference service and planned local-first chatbot/agent network.

**Portability checkpoint (2026-12-15):** The existing model-serving daemon and CLI are OpenBSD-specific. The new `nanshe_core` library and its eight CTests are portable and can be configured on Windows without compiling the Unix sockets or OpenBSD hardening. This is **not yet a working Windows chatbot, daemon or GPU inference build**.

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
cmake -S . -B out\win-x64-Debug -G Ninja -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DNANSHE_BUILD_RUNTIME=OFF -DBUILD_SHARED_LIBS=OFF
cmake --build out\win-x64-Debug --parallel 4
ctest --test-dir out\win-x64-Debug --output-on-failure
```

The native Windows acceptance gate needs actual VS2022 x64 Developer CMD output at an exact source SHA. Portable simulation or Linux tests cannot replace that gate. `NANSHE_BUILD_RUNTIME=ON` is currently supported only on OpenBSD, where the vendor's `llama` CMake target is linked to the original daemon; Windows deliberately fails configuration if this is requested. The user-supplied model/llama inference path has not been validated by this checkpoint. CUDA/RTX work and agent orchestration are subsequent milestones.

## Architecture

- `src/core/IEngine.h` - platform-neutral engine interface.
- `src/core/PromptRequestProcessor.*` - bounded prompt validation and engine dispatch (no sockets or model).
- `src/platform/openbsd` and `src/daemon` - existing OpenBSD event-loop implementation.
- `src/engine/llama` - experimental llama.cpp adapter.
- `tests` - eight CTest-registered deterministic contracts for the production prompt processor.

No network exposure, autonomous tool execution, storage or VPS provisioning is introduced by this checkpoint. Private owner handoffs and instructions live in the **private** VirtualCompany repository, not here.
