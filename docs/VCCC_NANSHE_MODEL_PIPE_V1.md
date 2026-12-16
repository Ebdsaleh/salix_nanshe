# Salix Nanshe -> VCCC live NSH1 model pipe (source candidate)

Date: 17 December 2026, Australia/Brisbane.
Owner directive: Build -> Cover -> Review -> Improve.

## Architecturally grounded contract

VCCC dev owns a Win32/DirectX11 GUI with a worker-thread chat service and
a selectable `SelectableNansheClient` named-pipe transport, using NSH1 v1.
Until this tranche VCCC's header read timed out at 6 seconds, while real
Granite CPU generation measured 20-35 seconds per focused request.

Nanshe now builds `nanshe-model-pipe.exe` when the pinned CPU llama.cpp
backend is enabled. The owner launches it EXPLICITLY with a trusted GGUF
and chosen source root. It owns ONE `GraniteConversationEngine` in ONE
`InferenceWorker` and accepts sequential current-user local-only named-
pipe clients through the existing `NamedPipeServer` with NSH1 magic/version,
bounded prompt/response frames and ACK. No service, scheduled poll,
elevation, default model downloads, or unattended startup is introduced.

VCCC `dev` has a complementary bounded 120-second **response-header**
wait (only), retaining 6-second transfer/payload limits; its chat
request already runs off the GUI thread. It retains explicit MOCK/PIPE
selection, no fallback after real-model failure, and an offline
7.1-second delayed-pipe regression. Both repositories require native
MSVC validation at their own exact current SHAs.

## Operator commands

Start Nanshe from the Salix Nanshe VS2022 x64 Developer CMD checkout:

    call scripts\windows\nanshe.bat sync-model
    call scripts\windows\nanshe.bat model-pipe active_model "%CD%"

This remains running only in the foreground. In VCCC Settings explicitly
select the real Nanshe named pipe (`\\.\pipe\salix-nanshe-v1`), then
send a normal chat prompt. An explicitly typed `/repo` query returns
model-generated text with separately labelled verified source lines.
Other explicit operator routes: `/file`, pinned public `/github`,
and fixed-host Wikipedia `/web`. There are NO autonomous tool calls.

Cross-repository reproducible two-request probe:

    call vccc.bat full
    call vccc.bat nanshe-model-demo "NANSHE_MODEL_PIPE_EXE" "TRUSTED_GGUF" "ALLOWED_SOURCE_ROOT"

The VCCC supervisor starts a unique private named pipe, launches one
operator-authorized model process with `--max-requests 2`, then the
actual `SelectableNansheClient`. It checks a real Nanshe greeting
and a grounded `InferenceWorker::InferenceWorker` answer with
`src\core\InferenceWorker.cpp` line citation. Raw stdout/stderr for
both processes are archived privately using VCCC's existing run ID.
The VCCC command requires all three explicit arguments; it does NOT
guess paths, switch branches, pull, or install services.

## Known limitations

An available named pipe proves neither binary identity nor a trusted
server: same-user impersonation remains possible. This source is an
operator-controlled DEVELOPMENT endpoint, not production authenticated
service. Model inference itself has no cooperative cancellation, though
the supervisor can kill a timed-out child process; the GUI may wait
up to the bounded model header deadline. There is no multiclient
session identity, encrypted chat transport, Windows Service install,
persisted model history across pipe runs, or reliable source factuality
proof. Responses carry separately printed source excerpt and generated
answer; the user must still assess the model's interpretation.

Native CTests with mock engines do NOT prove real GGUF or VCCC end to end.
Do not merge or release; preserve original run-ID PASS and RED evidence.
