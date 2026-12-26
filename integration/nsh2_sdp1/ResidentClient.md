# Private resident client v1

Experimental developer integration for VCCC. Start one trusted bridge per
conversation with private stdin/stdout pipes. Do not expose it on a network.
The bridge launches and authenticates its own service, with no global PID or
pipe discovery. It cannot attach to another operator's process. Keep the
bridge alive across requests. Run the [build steps](Resident.md) first.

From the checkout root, the following smoke commands create temporary synthetic
GGUFs, run the actual client, and need no owner weights or network.

Linux

```bash
python3 -B integration/nsh2_sdp1/resident_smoke.py build/chat/nanshe-packet
```

Windows x64 Developer Command Prompt with CHAT set per Resident.md

```bat
python -B integration\nsh2_sdp1\resident_smoke.py "%CHAT%\nanshe-packet.exe"
```

For the host application use the same trusted arguments as resident.py,
substituting resident_client.py. Pass an argument vector without a shell.
Use a trusted matching checkout, CPU executable and adjacent Windows DLL,
a private store, unique 32-hex key, granite or qwen4, local model and optional
last trusted --pin. Do not accept configuration from the message stream.
The desktop client owns conversation selection and its durable journal.

## Host protocol

Use UTF-8 JSON objects, one per LF line. Input limit 8192 bytes before LF,
queue depth 16. Use one writer. Drain stdout continuously and keep stderr
separate. Allow 128 KiB per output line. Never render text as executable
markup. EOF or oversize input closes the connection. Do not log private data.

Every event carries contract nanshe.resident-client/1, seq (increases from 1),
session (random epoch), state, event, request, ticket and correlation.
The last three may be null. Tickets, correlations and load_serial are decimal
strings for lossless 64-bit handling. The session is a routing guard, never
a credential. Trust rests on private inherited pipes and authenticated local
peer handles. This interface provides no encryption.

Wait for connecting and then ready. The service and resources probes must
agree on experimental mask 48 and CPU support. Ready additionally requires
authenticated bootstrap after model load. Inspect capabilities, remaining,
key, pid, pin and last. Negotiation is independently verified each turn.
Send the current session in every command. Exact fields are required.

| op | Additional fields | Effect |
|---|---|---|
| status | none | Snapshot of state, active identity and remaining capacity |
| submit | request, text | Increasing positive 31-bit integer and up to 1024 UTF-8 bytes |
| cancel | request, ticket | One Stop for the current accepted request |
| receipt | request, ticket, correlation, sha256 | Confirm locally staged delivery |
| recover | none | Explicit restart only from recoverable offline state |
| close | none | Cancel if active, then close |

Use one in-flight request. Observe negotiated, accepted and zero or more
preview deltas. Append only for matching identity. A rejected command leaves
the active request intact. A refusal can omit Accepted. stop_requested is
local intent. Only cancel_acks and the terminal outcome establish what won.

For delivery, verify the exact UTF-8 text digest, correlation, ticket and
80-byte Final (hex encoded per [service v1](service-v1.json)). Stage in the
client journal and automatically echo the matching receipt within four
seconds and the remaining NSH2 deadline. No interactive approval belongs here.
The bridge sends wire Ack only after matching delivery for completed output.
Noncompleted outcomes use settling and do not require a host receipt.
Late provisional events never replace a delivery. Use terminal text as
authoritative. Example exchange logic is executable in resident_smoke.py.

Terminal includes the validated Final, result (completed, partial, refused,
failed or cancelled), stop and diagnostic numbers, backend, cancel_sent,
cancel_acks, ack_sequence, acknowledged, settled, committed, pin and model
counters. Only promote a completed, committed turn after independent snapshot
readback. Keep the pin with the journal. The local plaintext snapshot is a
bounded inference cache of four pairs. No other outcome advances it.

A disconnected event invalidates the active stream. Missing terminal never
means success. If uncertain or held, reconcile the journal and trusted snapshot
before another launch. Do not guess a pin or replay a request. If recoverable,
recover creates a fresh session using the last verified pin. Keep request IDs
increasing. Idle yield, 59-second prompt expiry and the 16-turn limit can
require recovery. An initial startup failure exits the bridge. Treat unexpected
bridge EOF as unconfirmed, even if an earlier delivery was visible.

## VCCC coordination

Reviewed VirtualCompanyCommandCentre dev 2e897173f4152abd472f710680dca3ffa32723b8
windows_nsh2_transport.hpp, windows_nsh2_endpoint.hpp and windows_nsh2_panel.hpp.
The existing Port retires a process per exchange. This facade instead owns
exchange and retires each turn while retaining the worker. Adapt at the
application Result/Journal boundary. Do not pass JSON to Port::send or
start two wire controllers. VCCC maps progress, stages delivery, validates
the terminal, and decides display and journal policy. No VCCC code changed.
Deployment of experimental mask 0x30, preview and journal semantics awaits
explicit product/security approval and paired native acceptance. NSH1 and
the existing wire have not changed.
