# Nanshe Windows named-pipe transport v1 (experimental)

Status: development wire contract; NOT a deployed Windows service or agent transport.
Design: local Windows-only named pipe, single in-process request handler for one connection.
Named pipe: `\\\\.\\pipe\\salix-nanshe-v1` (default). Test names begin with
`\\\\.\\pipe\\salix-nanshe-`; path suffixes must not contain more separators.
Security: explicit DACL grants generic access to the server process user's SID;
`PIPE_REJECT_REMOTE_CLIENTS` rejects remote SMB pipe access; the first-instance
flag blocks another existing same-name server instance. These are *not* protection
against same-user impersonation/spoofed servers; authentication and Windows
service lifecycle must be reviewed before secrets or privileged tools are used.

## Framing

The wire protocol is byte-oriented. Header length is exactly 12 bytes:

| Offset | Length | Data |
| --- | ---: | --- |
| 0 | 4 | ASCII `NSH1` |
| 4 | 2 | unsigned little-endian version = 1 |
| 6 | 2 | unsigned little-endian type: 1 Prompt, 2 Response, 3 Error |
| 8 | 4 | unsigned little-endian payload length in bytes |

A Prompt payload may have 0..1024 bytes; an empty request is rejected by the
application processor. Response/Error payloads may have 0..65536 bytes.
Invalid magic/version/type or oversized frame is rejected before allocating
payload storage. A request opens one pipe instance and sends one complete
frame. After receiving a complete Response or Error, the client sends the
single ACK byte `0x06` to allow bounded server-side disconnection. Both sides
process short reads/writes; the named-pipe operations have a finite 5-second
timeout. The current prototype serves **one** request per server instance.

No TLS, TCP, cloud routing, session memory, streaming, cancellation of model
inference or Windows Service Control Manager lifecycle exists. No llama.cpp
model is loaded by the named-pipe library's CTests. Do not treat the protocol
magic or frame version as authentication. The existing OpenBSD client/daemon
remain on their original different Unix-domain protocol; cross-platform
interoperability is not yet implemented.

## Evidence and checkpoints

- ERIDU at source `f1085a0`: native MSVC portable core configure/build,
  8/8 CTests PASS, no Windows transport involved.
- Portable frame codec: 12/12 C++17 GCC 14.2 PASS on Linux using exact
  Git-blob-identical files, compiled with `-Wall -Wextra -Wpedantic -Werror`.
- Windows named-pipe C++ source: statically reviewed only; first x64 MSVC
  compile/integration tests pending. Windows native candidate should register
  26 tests (8 core, 12 framing, 6 named pipe). If a test fails, preserve all
  original RED logs and stop the affected promotion.

## Console demonstration candidate (not yet native validated)

The Windows-only `nanshe-dev-server` owns an explicitly labelled fake echo IEngine and a console Ctrl+C/Break handler. It serves one named-pipe request per connection and then re-enters a bounded accept loop; the separate `nanshe-win-client` provides a local interactive prompt. Nothing loads GGUF or exposes agent tools. Two additional Windows CTests cover repeated pipe connections and client-side oversized prompt rejection, bringing the expected Windows CTest registration count to 28 (8 core + 12 frame + 8 pipe). All 28 registrations and the DEV executable build have **owner-native evidence** at `44de664`. Their interactive process lifecycle was not observed in that log.

## Two-process smoke candidate

The DEV server now accepts `--once` and optional `--pipe` in addition to its Ctrl+C-driven default run loop. The DEV client accepts `--prompt` and `--pipe`, converting command-line Unicode to UTF-8 before framing. Three Windows-only CTests launch two real, separate console processes and test one-shot echo, empty-prompt rejection, and UTF-8 round-trip. CTest processes have an outer 30-second limit; child waits are bounded, and any child remaining after test exit is terminated by the harness. New total on Windows: **31** (8+12+8+3). The source is a candidate pending actual MSVC build and 31/31 native CTests at its exact SHA. No language model, service installation, or agent privileges are involved.

## Opt-in CPU-only inference seam

The existing local named-pipe transport remains a fake-engine DEV-only demo. An entirely separate `NANSHE_ENABLE_LLAMA` build path compiles the pinned vendored llama.cpp and a one-shot `nanshe-model-probe`, with no network listener or agent tools. This is NOT yet wired into the Windows named-pipe server. A bounded raw prompt uses a fresh KV state per call, a 2048-token context and up to 128 greedy output tokens. This must pass MSVC compile and GGUF runtime validation separately; `nanshe full` keeps the existing 31-CTest baseline untouched.

## Granite 3.3 instruction-format development boundary

A separate single-turn CPU-only model `model-chat` probe is now being
developed. It is NOT wired into the named-pipe library or the DEV fake echo
server. It uses a fixed system message, a bounded user prompt, explicit
metadata validation and the pinned llama.cpp Granite text-only template.
See `docs/GRANITE33_TEXT_CHAT.md`; no tool execution or model-backed
persistent daemon is enabled by this change.

## OpenBSD failure boundary and one-shot Granite pilot

The OpenBSD historical event loop and its risks have been reviewed in
[OpenBSD listener lessons](OPENBSD_LISTENER_LESSONS.md). No specific historical
crash root cause is verified. The new `nanshe-model-loopback` runs **one**
request through a genuine Windows pipe and exits; it is neither a stateful
listener nor a production service. A client may wait at most 120 seconds for
a response header; the model's inference itself has no cancellation deadline,
and the program can still wait on its model thread after client timeout. Do
not run it unattended or with privileged tools. New model tests are pending
ERIDU acceptance.
