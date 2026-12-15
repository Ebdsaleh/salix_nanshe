# Salix Nanshe

Experimental C++17 local inference service and planned local-first chatbot/agent network.

**Portability checkpoint (2026-12-15):** The existing model-serving daemon and CLI are OpenBSD-specific. The `nanshe_core` library and its eight original contract CTests have now PASSED native MSVC validation on ERIDU at source `f1085a0`. A second candidate adds a portable wire-frame codec (12 more CTests) and a Windows-only named-pipe one-shot transport (6 mock integration CTests). This is **not yet a working Windows chatbot, daemon or GPU inference build**.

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

ERIDU native core validation at `f1085a0` is GREEN: CMake configure/build and 8/8 CTests, zero failures. The new framing and Windows named-pipe prototype (26 CTests total on Windows) still need actual VS2022 x64 Developer CMD output at a NEW exact source SHA. Portable simulation or Linux tests cannot replace that gate. `NANSHE_BUILD_RUNTIME=ON` is currently supported only on OpenBSD, where the vendor's `llama` CMake target is linked to the original daemon; Windows deliberately fails configuration if this is requested. The user-supplied model/llama inference path has not been validated by this checkpoint. CUDA/RTX work and agent orchestration are subsequent milestones.

## Architecture

- `src/core/IEngine.h` - platform-neutral engine interface.
- `src/core/PromptRequestProcessor.*` - bounded prompt validation and engine dispatch (no sockets or model).
- `src/platform/openbsd` and `src/daemon` - existing OpenBSD event-loop implementation.
- `src/engine/llama` - experimental llama.cpp adapter.
- `src/transport/FrameProtocol.*` - versioned, size-bounded, little-endian 12-byte framing.
- `src/platform/windows/WindowsNamedPipeTransport.*` - one-shot local Windows named pipe, explicit current-user DACL and remote-client rejection. Library and tests only; not a Windows service or public interface.
- `tests` - 8 core + 12 portable wire-frame + 6 Windows-only mock integration CTests (26 registrations expected on Windows; newly added tests NOT yet native-validated).

No TCP listener, autonomous tool execution, persistent memory, public internet exposure or VPS provisioning is introduced by this checkpoint. The named-pipe prototype is current-user-only but not yet production security-audited. It is vulnerable to same-user peer impersonation and has no agent permissions or session authentication; do not use it to transmit secrets or expose sensitive tools. Private owner handoffs and instructions live in the **private** VirtualCompany repository, not here.

Framing and named-pipe details: [Windows transport protocol](docs/WINDOWS_TRANSPORT_V1.md).
