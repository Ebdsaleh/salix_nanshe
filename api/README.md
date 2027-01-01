# Salix Nanshe C++17 API v1

Use the library in a trusted host process on Linux or Windows x64. It runs local inference directly. It starts no service, opens no network endpoint, grants no tools and does not read or write NSH2 history files. Load only locally authorised GGUF files. Existing resident and VCCC consumers keep their current contracts.

## Try two turns on CPU

From the repository root with CMake 3.22+, Ninja, C/C++17 toolchain and the existing fixture dependencies (Python 3.9+, numpy and vendored gguf-py), choose an unused build path outside the repository.

```sh
cmake -S api -B ../api-build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build ../api-build --parallel 4
ctest --test-dir ../api-build --output-on-failure
../api-build/salix-chat ../api-build/synthetic.gguf
```

Run the suites sequentially on an otherwise free per-user reservation pool. The idle test holds the model for 61 seconds. The generated Granite weights intentionally produce Hello synthetic. Context is checked by comparing the same question with and without committed history. This fixture measures plumbing only. Use a local Granite 3.3 model in place of the fixture or append qwen4 for the Qwen4 profile.

For a CMake host enabling C and CXX, include this entry point once in a fresh build, without separately adding the Nanshe root. The example and tests default off in a parent build.

```cmake
add_subdirectory(path/to/salix_nanshe/api salix)
target_link_libraries(my_application PRIVATE Salix::Nanshe)
```

Include `<salix/nanshe.hpp>` and use `salix::nanshe::v1`. See Example.cpp for the complete consumer. This is a source interface. Build the host and library together with matching C++ runtime settings.

## Lifetime and results

- Keep Engine alive through all calls. It owns one governed model and up to eight in-memory Core sessions. One model slot is available per linked library instance. Contending and recursive calls return Busy. The host must synchronize destruction and access to its own arguments and output containers.
- Supply a fresh Request for each load or send. Another thread or the preview callback may call cancel(). Keep the request alive until both operations return. A winning cancellation prevents publication. Cancellation is cooperative at load, prefill and decode boundaries. A blocked callback or device operation cannot be preempted.
- Preview runs synchronously on the sending thread. Each short-lived view is the cumulative UTF-8 prefix. Treat it as provisional untrusted text. Return promptly. A throwing callback stops the turn. Only the returned Reply is terminal. Check status, reason and committed. Partial, failed, refused and cancelled turns never enter replay. The host owns display and any durable transcript.
- A successful send atomically publishes one user/assistant pair. History exposes bounded replay, up to four pairs and 2048 bytes total. Input is at most 1024 bytes. Output is bounded to 16384 bytes and replay may be excerpted to 1024 bytes. Inspect excerpted and omitted_pairs. Closing a session invalidates its copies. Unload, destruction, pressure or 60 seconds idle retires all in-memory sessions. Reopen explicitly after reloading. Status queries do not prolong residency.
- Default turn ceiling is 240000 ms. Zero token override uses adaptive Core limits. Threads range from 1 to 4, context from 256 to 2048 in steps of 256. Zero optional memory budgets retain governor defaults. The diagnostics counters refer to this engine instance. Token and timing fields are backend observations when available. Zero counters on preflight errors give no inference measurement.
- CPU is default. For Windows CUDA build with NANSHE_CUDA_BUILD=ON, GGML_CUDA=ON, CMAKE_CUDA_ARCHITECTURES=75 and the explicit CUDA 12 toolkit root and compiler. Make only the approved GPU visible. Set Device::CUDA, positive layers, the matching physical PCI address (dddd:bb:dd.f or zero-extended domain) and optional VRAM caps. The example accepts MODEL qwen4 PCI for 12 layers. A nonmatching device is refused. Layer selection pins the visible device and never asks for a fallback. Diagnostics.layers is configuration. Reply.verified_gpu_layers requires successful placement checks for model, prefill and decode.

## Reuse and ownership

Core owns this facade, the session adapter in Turn.cpp, ConversationSessions, replay projection and the resident admission and reservation path. The adapter supplies a session snapshot to the existing typed engine and compiles out extension routing only for this library. Resident callers still use their original History snapshot and dispatch. Backend owns GraniteConversationEngine, Llama_Engine and CUDA execution. VCCC owns presentation. No shipping endpoint, protocol, Git reader, ABI distribution or release change is included.
