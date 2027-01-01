# Nanshe Windows CUDA acceleration — opt-in source candidate

Source development branch: `test`. Owner CUDA implementation directive: 17 December 2026.
Status: **SOURCE ONLY / ERIDU CUDA NATIVE VALIDATION PENDING**. The known
141/141 CPU acceptance belongs to the earlier pinned source revision,
not automatically to this CUDA candidate.

## Architecture / compatibility

- The default CPU build and `sync-model` remain CPU only
  (`out/win-x64-Debug-llama`, `GGML_CUDA=OFF`). No implicit pull,
  environment mutation, CUDA install, model download or driver change.
- Explicit CUDA build: `out/win-x64-Debug-llama-cuda`, `GGML_CUDA=ON`,
  `NANSHE_CUDA_BUILD=ON`, `CMAKE_CUDA_ARCHITECTURES=75`. It uses the
  *existing pinned* ggml/llama.cpp source and a specifically selected CUDA
  toolkit. The optional third-party CCCL fetch is disabled.
- CPU-only Nanshe/OpenBSD daemon compilation retains its own backend
  adapter and portable offload policy linkage.
- The NSH1 frame format, source-root boundary, worker, named-pipe ACL,
  model profiles, retrieval commands and VCCC private managed-pipe/PID
  model have not changed. VCCC continues to select a real model explicitly.

## Operator toolkit setup (VS2022 x64 Developer CMD)

```bat
call scripts\windows\nanshe.bat set-cuda-root "C:\Tools\Nvidia\CUDA\v12.9"
call scripts\windows\nanshe.bat cuda-doctor
```

The toolkit root must be absolute, local, existing and contain a working
`bin\nvcc.exe` reporting supported CUDA 12.x/13.x. The saved file is
`%LOCALAPPDATA%\SalixNanshe\cuda_root.txt` only. Resolution priority:
explicit `NANSHE_CUDA_ROOT` (an invalid override fails closed), the saved
setting, then compatible `CUDA_PATH`/`CUDA_HOME`/`CUDA_ROOT`/PATH
discovery. No global environment variables, registry or drivers are edited.

`model-cuda-full` performs isolated configure/build/all registered CTests.
The GPU build is never automatically enabled by ordinary CPU commands:

```bat
call scripts\windows\nanshe.bat model-cuda-full
```

## Runtime GPU selection

An operator-controlled GPU-layer count from 0 to 128 is required for
offload; zero is CPU-only, including in a CUDA-capable binary.
The real `nanshe-model-pipe.exe` supports
`--gpu-layers N` and optional `--allow-cpu-fallback`.
A positive request without a detected GPU backend fails closed by default.
A GPU model/context load error may retry CPU only when the fallback
flag is explicitly given. Normal CPU builds cannot silently satisfy an
unqualified GPU request.

For a VCCC-managed child, choose **the CUDA-build**
`nanshe-model-pipe.exe` using the existing GUI selector, then launch
VCCC from a VS Developer CMD in which the operator explicitly sets:

```bat
set NANSHE_GPU_LAYERS=12
rem Start VCCC using its existing local vccc.bat workflow.
```

The environment is inherited by VCCC's managed child, **not** saved
globally or passed over NSH1. Explicit `--gpu-layers` takes precedence.
Malformed/empty/out-of-range selections are rejected. To compare with
CPU, set `NANSHE_GPU_LAYERS=0` and start a new child. This is a
development interoperability path: no VCCC source change or new GUI
control is claimed.

## Evidence and performance

The Nanshe model loader reports `cuda_compiled`, GPU runtime
availability/device name, requested and configured model-layer counts,
GPU free/total memory observations, CPU fallback state and load status.
It deliberately reports `actual_gpu_layers=UNVERIFIED` without an
independent physical offload record. The pinned llama.cpp native log must
show a positive `offloaded N/M layers to GPU` before a GPU result is
accepted. Per-response logs report generated token count and
generation-phase wall seconds/tokens/sec, not source text or prompts.
Measured speed is not automatically attributable only to GPU.

A single opt-in owner-native **consolidated** acceptance run:

```bat
call scripts\windows\nanshe.bat model-cuda-accept "GRANITE.gguf" "QWEN.gguf" "NANSHE_SOURCE_ROOT" "12"
```

This executes CUDA configure/build/all discovered CTests, unchanged
CPU model configure/build/all discovered CTests, then three separate,
operator-authorised real NSH1 demonstrations: Granite GPU, Qwen4 GPU
and Granite `--gpu-layers 0` on the CUDA-capable binary.
Each real process returns a model reply and a labelled line-cited
`/repo` response. The supervisor checks source citation separation,
non-synthetic replies, native CUDA offload lines, bounded child exit,
per-request latency and generated-token throughput. It saves raw server
and client stdout/stderr in one unique private evidence run/ZIP even on RED.
The CPU/no-model CTests and Python parser fixtures are not substitutes
for physical CUDA output.

Real GPU acceptance remains pending an ERIDU MSVC/NVCC build and native
evidence. Never infer it from toolkit detection, compilation alone, a
named pipe, a fake engine, or an unverified completion.

## Boundaries

No model download, cloud spend, CUDA driver/clock modification, automatic
device selection across multiple GPUs, privileged service, new agent
permissions or PR merge. OpenBSD port is retained. No production process
identity authentication or in-flight decode cancellation is promised.
The observer's GPU free-memory snapshots may include allocations from
other processes; they do not alone prove actual offloaded-layer count.
Keep owner paths and original model evidence private under VirtualCompany.
