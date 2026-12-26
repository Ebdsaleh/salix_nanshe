# NSH2 and SDP1 interoperability candidate

This optional target runs Nanshe as a separate, single-turn Windows or Linux process under an authenticated local controller. The root build and the legacy endpoints are unchanged. It uses the existing InferenceWorker, Profile 1 terminal codec, SalixDataPacket codec, generation loop and research lane. It does not install a listener. See the [Windows launch and pairing contract](Windows.md). A persistent model service and the GUI are outside this target.

See [service v1](Service-v1.md) for offline discovery, model controls, restart checks and the client conformance suite.

## Reproduce

Run from the Nanshe repository root with CMake 3.22+, C++17, Ninja, Python 3.9+ and OpenSSL 3 development files. The Linux adapter requires pidfd_open and AF_UNIX SOCK_SEQPACKET. All registered tests use synthetic data. No external service or model weights are needed.

```sh
cmake -S integration/nsh2_sdp1 -B ../packet-build -G Ninja -DNANSHE_ENABLE_NET=ON
cmake --build ../packet-build --parallel 4
ctest --test-dir ../packet-build --output-on-failure -V
```

Set NANSHE_ENABLE_NET=OFF to build without network code. To add native peer checks, pass -DVCCC_CODEC_ROOT=/absolute/path/to/VCCC at configure time. The path must be a trusted checkout with the research_consignment datapacket and sha256 headers and sources. The native codec is loaded only in the test controller and vector test. The Nanshe binary has no VCCC dependency. Without the peer checkout the Python controller uses an independent reference codec. On systems other than Windows and Linux only the portable vectors and reference bytes are registered.

For an interactive smoke check on Linux, run these commands from the same root. Each invocation starts a fresh process. The second uses the first acknowledged pin.

```sh
store=$(mktemp -d)
key=11111111111111111111111111111111
client=integration/nsh2_sdp1/run_turn.py
bin=../packet-build/nanshe-packet
first=$(printf 'My keyword is willow' | python3 -B "$client" "$bin" "$store" "$key" new --fixture)
printf '%s\n' "$first"
pin=$(printf '%s' "$first" | python3 -c 'import json,sys; print(json.load(sys.stdin)["next_pin"])')
printf 'recall' | python3 -B "$client" "$bin" "$store" "$key" "$pin" --fixture
```

The fixture emits backend 4 and uses deterministic tokens. In fixture mode the prompt `slow` allows a Stop test with Ctrl+C. A click latches one Cancel after Accepted. The controller reports an unconfirmed Stop after five seconds and waits for Final. It never signals the model process to cancel. JSON output includes the terminal outcome, backend, stop reason, diagnostic and the next pin. Exit 0 means Completed and acknowledged, 3 means another verified terminal, and an error means confirmation failed. Keep the previous pin until a successful commit. On uncertainty reconcile explicitly and never auto-retry.

For real local inference configure with -DNANSHE_ENABLE_LLAMA=ON, choose a separate private store and replace --fixture with --granite /absolute/path/to/model.gguf or --qwen4 /absolute/path/to/model.gguf. Model load precedes Hello and is repeated each turn. The default is offline. With a model, --search-open-first explicitly sends the current question to Wikipedia and approves reading its first result. With --page the first stdin line is the operator-approved HTTPS URL and the remaining input is the local question. Both use the existing LiveReadingFetcher, ResearchSession, DPM1 requests, DPR1 event journals and untrusted-source prompt builder. Tests substitute only the resolver and hop transport. A citation identifies the source used to construct the prompt. It cannot prove every generated claim. No execution, credentials, chat history or automatic follow-up requests are delegated to retrieved content.

## Experimental compatibility decision

This target requires exactly 0x30 in both Hello and Caps. Bit 4 retains Profile 1 control semantics. Experimental bit 5 requires SDP1 carriage, context and evidence rules below. A plain Profile 1 peer forbids bit 5. Both sides must opt in to this proposed mapping before interoperating. Do not silently downgrade, reuse the staged codec or advertise these bits in a shipping endpoint. No Windows access mask, peer-binding exception or transport-end emulation is implied.

On Linux the managed launcher creates a private socketpair with SO_PASSCRED on both ends and passes only the child's end as stdin. The child validates peer PID against its living parent, a held pidfd, UID and GID. The controller checks a one-byte zero bootstrap record's kernel credentials against the held child before Hello. Both check credentials on every subsequent record. Every NSH2 frame occupies one record. SHUT_WR provides positive directional End. A zero-length record is invalid. The trusted launcher chooses conversation, previous pin, backend and route out of band for each turn. This local boundary assumes a trusted controller, binary and private store. It provides neither encryption nor protection against a compromised account. Packet SHA-256 detects content damage.

The exact executable contract is in Wire.cpp, Endpoint.cpp and witness.py. All integers are little-endian. golden.json gives complete synthetic wire bytes for success and cancellation. Use the shared Hello through Accepted prefix, then either Body, Final and Ack or Cancel, CancelAck, cancelled Final and cancelled Ack. Directional End follows the last frame in each direction. golden.py --check regenerates and compares these bytes.

* The 24-byte header is NSH2, u16 version 2, u16 type, u32 payload length, u64 request ID, u32 sequence. Sequence starts at zero independently per request and direction.
* Request 1 uses Hello (1) and Caps (2), each three u32 values for decoded body cap 1..16384, prompt cap 1..1024 and features. Session (8) follows Caps at sequence 1 with two separate random 16-byte epoch and nonce values, worker u64, child PID u32 and reserved zero u32.
* Derive a nonzero SDP1 correlation by interpreting the first eight SHA-256 bytes of epoch || nonce || 32 lowercase ASCII hex conversation digits || one route byte as little-endian u64. Routes are 0 chat, 1 search-open-first and 2 page. The same correlation applies to each outer data object of that exchange. Header IDs and worker ticket remain distinct. Each role is accepted once, in order. A new connection uses a fresh epoch and nonce.
* Optional controller Context (14) uses request 1 sequence 1 in supplied mode only. Page (12) is required for route 2 at the next request 1 sequence, carrying one SDP1 URL of at most 1024 text bytes. Prompt (3) starts request 2 at sequence 0. Page, Prompt, Body and Source each contain exactly one SDP1 PassiveText packet, MIME text/plain, 74 bytes of overhead. No raw data fallback. Validate strict UTF-8 and literal safety. Empty or invalid wire closes. BOM, NUL, forbidden controls and whitespace-only input receive BadInput. A leading slash after ASCII whitespace receives UnsupportedProfile. Pre-admission refusal is Final at sequence 0 with ticket zero and no Accepted.
* Accepted (9) carries ticket u64, zero u32 queue and cancellable u32=1. Cancel (7) uses sequence 1..8, nonce and ticket u64. The server compares them with the bound admission. It sends each owed CancelAck (10) before sealing, with atomic status u16, phase u8, zero u8 and echoed sequence u32. A control crossing the seal consumes a sequence without changing settlement. No progress frames are negotiated.
* For a research answer Source (13) immediately precedes Body (4). Its five LF-separated lines are [1] plus a space and title, final URL, retrieval UTC, lowercase SHA-256 of retrieved bytes and warning or untrusted. Limit 4096 text bytes. Display as inert data. Body is absent when no text was produced. Final (5) is the unchanged 80-byte Profile 1 typed settlement. Its body length and SHA-256 cover the decoded UTF-8 bytes. Validate outcome, stop, check, backend, counters, diagnostic, flags, ticket and digest as a unit. Mock is forbidden for real models.
* The client keeps a verified Final even on a subsequent transport fault. It sends the empty Ack (6) at the next sequence only after a valid transcript and positive End. The server requires Ack and client End with no trailing bytes. Hello, Prompt, turn, settlement, delivery and receipt use Profile 1 absolute deadlines. One ticket, no queue sharing, no reuse. On loss the orphan is cancelled cooperatively. Failure to retire is quarantined. A backend that never returns can still hold the process during worker destruction. A timeout never proves the backend stopped.

## Explicit committed context

A controller supplies a private owner-only directory, a nonzero 32-character lowercase hex conversation ID and either new, the SHA-256 of the last accepted file, or supply: followed by that trusted digest. In supply mode the destination must be empty for that ID. Send the exact previous file in a fresh correlated SDP1 PassiveBinary application/octet-stream Context packet. The controller owns the trusted pin. Never accept an arbitrary transcript and its self-declared digest as a commitment. No epoch is implicitly resumed. A stateless bounded engine stage receives a projection of previously committed pairs. Final flag bit 1 remains clear. Durable publication occurs separately after receipt and same-ticket retirement.

The private file is an SDP1 PassiveBinary application/octet-stream object correlated to the last accepted exchange. Its payload is CTX followed by byte 1, the 32 ASCII ID bytes, fixture marker u8 and count u8. Each of 1..4 rows is correlation u64, Ack sequence u8, exact Completed Final, then two length-prefixed SDP1 packets (u32 byte lengths) for the original prompt and answer. Stored bytes are capped at 72 KiB. Check the enclosing and inner digests, identity, backend domain, distinct correlations, terminal shape and exact end. Replay uses the existing four-pair, 2048-byte ConversationHistory and 1024-byte answer projection. Linux writes use a directory lock, private files, fsync and atomic replacement. The Windows adapter uses private handles, file flush and write-through replacement. The controller must retain the latest accepted pin independently for rollback detection. This store is plaintext and contains user content. Keep it out of version control and evidence logs.

See [offline resident chat](Resident.md) for multi-turn CPU inference, live previews, Stop, and restart.
