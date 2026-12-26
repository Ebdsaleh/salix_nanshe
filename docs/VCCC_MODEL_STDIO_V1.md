# Nanshe NSH1 model-backed stdio protocol — VCCC integration candidate

Date: 2026-12-16 (Australia/Brisbane).
Scope: a supervisor-launched, foreground local process; no Windows
service, TCP listener, socket, elevated permission or VCCC code change.
Status: SOURCE CANDIDATE, not owner-native accepted or security audited.

## Proposed parent-child contract

Binary application: `out\win-x64-Debug-llama\nanshe-model-stdio.exe`.
Start with one explicit trusted GGUF argument, inherited stdin/stdout
anonymous pipes; stderr is diagnostic only. The model is loaded once.
Keep stdout free of text logs because it carries ONLY framed data.

Framing reuses `src/transport/FrameProtocol.h` version 1 (NSH1):
12-byte header: 4 magic bytes `NSH1`, uint16 LE version=1, uint16 LE
frame type, uint32 LE payload length. Input type 1 Prompt <=1024 bytes;
output type 2 Response <=65536 bytes or type 3 Error with fixed text.
Zero-length Prompt requests a clean normal shutdown. EOF at the
start of a header also terminates. Invalid headers, truncated payloads
or unsafe framing fail closed; no resynchronisation is attempted.

One resident GraniteConversationEngine + InferenceWorker handles sequential
requests. Previous complete-turn history is bounded and not persisted
across process restarts. A failed generation produces a generic fixed
error frame without leaking backend details. Neither the wire data nor
the model can request host-tool execution. There is no session ID,
authentication within the child, multiclient listening, TLS, file access,
live research, job dispatch, streaming or active decode cancellation.

## Real parent/child acceptance test, separately opt-in

    call scripts\windows\nanshe.bat protocol-demo active_model

The Python 3 `nanshe_model_stdio_probe.py` supervisor launches one child
without a shell, passes three known bounded NSH1 requests and a zero-
length shutdown frame, parses precisely three response frames, and
writes private llama diagnostic stderr separately. It enforces a
180-second total process watchdog; killing a timed-out child is NOT
cooperative inference cancellation. It writes a run-ID evidence archive.
This proof must be executed on ERIDU; an offline CTest of header bytes
is not end-to-end framed model acceptance.

VCCC integration must separately review the actual parent process
lifetimes, same-user ownership, launch path and GGUF permission policy,
stdout contamination, errors, timeouts, session identity, Windows
handle inheritance and graceful shutdown. Do not wire it to production
VCCC automatically or merge a protocol contract without owner approval.
