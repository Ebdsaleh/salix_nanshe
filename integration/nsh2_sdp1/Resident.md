# Offline resident chat for Linux

Run from the Nanshe repository root. Use a CPU build, Python 3.9 or later, and a Linux kernel with pidfd support. This experimental local launcher takes no network connections and downloads nothing.

```bash
cmake -G Ninja -S integration/nsh2_sdp1 -B build/chat -DCMAKE_BUILD_TYPE=Debug -DGGML_NATIVE=OFF -DNANSHE_ENABLE_LLAMA=ON -DNANSHE_ENABLE_NET=OFF -DNANSHE_CUDA_BUILD=OFF
cmake --build build/chat --parallel 6
python3 -B integration/nsh2_sdp1/resident_demo.py build/chat/nanshe-packet
```

The demo generates tiny synthetic Granite and Qwen fixtures, runs real CPU decode, sends Stop, verifies cancellation and restart, and checks resource retirement. Repeated Z output is intentional. For interactive use set MODEL to a compatible local GGUF path. Select granite or qwen4 explicitly. Use a different private directory and nonzero 32-character lowercase hex key for each conversation.

```bash
python3 -B integration/nsh2_sdp1/resident.py build/chat/nanshe-packet "$HOME/.nanshe-chat" 1a2b3c4d5e6f708192a3b4c5d6e7f809 granite "$MODEL"
```

Enter a prompt up to 4082 UTF-8 bytes. Ctrl+C requests cancellation during generation. The command `/cancel some prompt` requests Stop immediately after acceptance. A racing completion can still win. `/quit` exits. Keep the latest printed pin separately. To restart, append `--pin` and the last verified 64-character digest to the same command. A missing or stale pin fails closed. The private SDP1 history is plaintext and bounded to four committed pairs. Never trust an unconfirmed file as its own rollback pin.

## Service boundaries

The controller starts a single resident process with a private inherited sequenced-packet supervision socket and up to 16 inherited one-shot channels. Each turn has fresh peer checks, Hello, Caps, Session, correlation and SDP1 Prompt, followed by Accepted, optional Cancel and CancelAck, SDP1 Body, Final, Ack and directional EOF as applicable. The experimental 0x30 wire contract stays unchanged. The resident service stays offline on CPU. It yields idle capacity when another controller queues. Idle auto-unload defaults to OFF. See [resident policy](ResidentPolicy.md) for explicit opt-in (one hour by default) and mandatory resource checks. There is no model-age cutoff. An active turn retains existing protocol deadlines.

The private launcher requests the next channel with N and ends with Q. Y indicates idle yield. P carries a correlated SDP1 text prefix directly from generation. Prefixes can be coalesced or dropped under backpressure. They are provisional, never commands or committed history. D reports the model load serial and unload count after transcript settlement. This launcher control channel is Linux-only and is not a VCCC wire extension. A positive commit requires a completed result, valid receipt, worker retirement and independently verified snapshot. Interrupted publication remains uncertain.

For automation, redirected output is JSON Lines. Process ready, accepted, preview and terminal events in order. Render preview deltas as passive text. Replace them with terminal text and use only the terminal committed flag and pin for history. Stop on error, blocked, unexpected EOF or missing terminal. Diagnostics may appear on stderr. Do not send private prompts or snapshots to evidence logs.

## Windows x64 resident operator (experimental, native qualification pending)

From a clean product checkout in the VS 2022 x64 Developer Command Prompt,
use x64 Python 3.9+ with CMake and Ninja. Build outside the checkout into
a private trusted path. Keep the DLL and executable from the same build.
No administrator rights, downloads, VCCC checkout or network are required.

```bat
set "CHAT=%LOCALAPPDATA%\NansheResidentBuild"
cmake -G Ninja -S integration\nsh2_sdp1 -B "%CHAT%" -DCMAKE_BUILD_TYPE=Debug -DB02_ERIDU=ON -DNANSHE_ENABLE_LLAMA=ON -DGGML_NATIVE=OFF -DGGML_CUDA=OFF -DNANSHE_CUDA_BUILD=OFF -DNANSHE_ENABLE_NET=OFF -DNANSHE_ENABLE_PDFIUM=OFF -DFETCHCONTENT_FULLY_DISCONNECTED=ON
cmake --build "%CHAT%" --parallel 4 --target nanshe-packet packet_resident
ctest --test-dir "%CHAT%" -R "^sdp1[.]windows[.]resident$" -V --no-tests=error
```

The demo generates offline untrained CPU fixtures. It checks complete, Stop,
complete with a single model load, restart and refusal of an old pin, idle
yield, live cancellation, partial output and released reservations. CTest uses
`/preview-stop message` to send Cancel after the first preview without
requiring a console signal. This does not verify physical console Ctrl+C.

For interactive use, set MODEL to an authorised local Granite GGUF, choose
a unique private directory on a local fixed drive without reparse points
and generate a new key once per conversation. The parent directory must exist.
The launcher creates the final directory with an owner-only security descriptor.

```bat
for /f %K in ('python -c "import secrets; print(secrets.token_hex(16))"') do set "CHATKEY=%K"
set "STORE=%LOCALAPPDATA%\Nanshe-%CHATKEY%"
python -B integration\nsh2_sdp1\resident.py "%CHAT%\nanshe-packet.exe" "%STORE%" %CHATKEY% granite "%MODEL%"
```

Enter a prompt, press Ctrl+C during a long reply, submit another prompt and
type `/quit`. For Qwen4 use the qwen4 profile with a matching file. Retain
the key, directory and latest committed pin privately. To resume, reuse those
values and append `--pin` followed by the last saved digest. Never substitute
a digest reconstructed from uncertain output. A stale pin must fail closed.
Use UTF-8 for redirected input. Empty input ends the session.

The local binding launches one supervised child and authenticates the two
directions of the control pipe. Each N requests a fresh random pipe name
inside that channel. The same pinned processes authenticate again for each
NSH2 session. Provisional prefixes are bounded to one outstanding write.
The controller acknowledges receiving Done with R and Yield with Q to keep
the child alive for peer checks. These are private transport operations,
never NSH2 receipts. Receipt validation and protected snapshot readback
remain mandatory. An unexpected exit or missing Done leaves the turn
unconfirmed. No attach-by-name, network listener or change to VCCC/NSH1.

The canonical Windows evidence workflow includes the DLL identity and the
new resident test alongside all 13 previous tests. Native acceptance requires
all 14 cases, verified evidence and postflight source identity. Existing
Windows failures and deployment holds remain open.

For a private application client with request-scoped Stop and staged receipts, see [Resident client v1](ResidentClient.md).

## Resident client routing M02

With the Linux CPU build above, run the independent client and service demo.

```bash
python3 -B integration/nsh2_sdp1/route_demo.py build/chat/nanshe-packet
```

### Online research in the resident bridge

Configure a separate CPU build for live capability. This does not enable any request by itself.

```bash
cmake -G Ninja -S integration/nsh2_sdp1 -B build/web -DCMAKE_BUILD_TYPE=Debug -DGGML_NATIVE=OFF -DNANSHE_ENABLE_LLAMA=ON -DNANSHE_ENABLE_NET=ON -DCORE_ROUTE_FIXTURE=OFF -DNANSHE_CUDA_BUILD=OFF -DNANSHE_ENABLE_PDFIUM=OFF
cmake --build build/web --parallel 5
python3 -B integration/nsh2_sdp1/route_demo.py build/web/nanshe-packet
```

The last command checks the live handler's sensitive-question refusal without a provider call. Append `--live` to explicitly attempt a public Wikipedia query for the latest SDL release. The demo uses a temporary registry, conversation and synthetic Granite model. It requires a cited result for that query. For deterministic page tests configure another build with the same options except `-DCORE_ROUTE_FIXTURE=ON` and pass `--fixture` instead. That test-only build uses Claudia's scripted resolver and transport with the research controller, including empty results and Stop during page reading. Never deploy the scripted build. The NET-OFF build cannot invoke research.

For ordinary client use, launch resident_client.py with the live executable, a private store, key, profile and authorised model as described below. Preserve the existing registry and other extensions. Enable online_research in the trusted registry before the turn. Verify ready.capabilities.resident_research is live. A request may transmit its question to the provider only with both online_research and online true. Keep fallback false unless a second, pre-delivery research decision is desired.

```json
{"op":"submit","session":"SESSION","request":1,"text":"What is the latest SDL release?","settings":{"local_notes":false,"online_research":true,"online":true,"fallback":false}}
```

Correlated research events carry status only. Handle offline, disabled, invalid_state, unavailable, searching, reading, runner_stopped, cancelled, no_evidence, error, invalid_result and cited. The adapter's held text response maps to no_evidence, including sensitive-query refusals. The adapter has a 12-second cooperative budget. The request's original Stop and terminal receipt rules remain authoritative. Use the request and ticket on cancel. Only the terminal event establishes the outcome. Treat content and links as untrusted, including generated claims. The cited event indicates returned excerpts and does not validate model assertions.


The private resident_client.py bridge accepts the following optional settings object on submit. Replace SESSION with the ready event's session. Continue handling previews, Stop and staging receipts as for any other resident-client/1 turn.

```json
{"op":"submit","session":"SESSION","request":1,"text":"search my notes for orbit","settings":{"local_notes":true,"online_research":false,"online":false,"fallback":false}}
```

All four settings must be booleans. Omission of the whole object keeps legacy chat with no dispatch. The private supervisor sends one permission byte with the turn start. Keep launcher, DLL and endpoint from the same build. No NSH2 or SDP1 changes. The original user message and only the staged, acknowledged final answer enter history.

Use a private per-conversation store. Its trusted extensions subdirectory must contain the registry's extensions.txt with explicit local_notes and online_research rows and, for notes, notes.txt. Example contents for the two files follow. Provision these via a trusted operator. Do not edit concurrently with reads or grant untrusted writers access.

```text
NSEXT1
local_notes 1
online_research 0
```

```text
NSNOTE1
NOTE 0 orbit 73
```

Core allows only "list my notes", "search my notes for QUERY" (128 bytes maximum), and research ask. Notes take priority. Current, currently, latest, today, web, online or news as whole ASCII words select research before inference. Both research and online permissions are required in addition to registered availability and persisted enablement. With fallback also enabled, who/what/when/where questions with no direct route withhold previews. A completed draft shorter than eight bytes or expressing one of the uncertainty phrases in Routing.cpp can be replaced once by cited excerpts and a bounded synthesis call. No recursive planning. Direct results are quoted to the model and appended to its answer. Treat all answer text as data. Citations indicate provenance only.

Refused operations produce a correlated refusal without changing the history pin. No generic command, path argument or extension identifier comes from model output. Inputs plus evidence must fit 1024 bytes, registry and note files each 16 KiB, response payload 768 bytes. During research the adapter polls the worker cancellation flag and propagates it to the active fetch.
