# Salix DataPacket v1 — portable passive data boundary

Status: development candidate on `test`; no final interoperable format or production
network security guarantee. Introduced after the Nanshe CUDA baseline
`abb3f00a52c98912139c2bbc17aba5274f028779`. This is not a new
repository. All three message families are independent of llama.cpp, NSH1,
CUDA, Win32, and any network transport.

## SDP1: passive typed packet

The packet starts with exactly 64 bytes, explicitly little-endian:

| Offset | Width | Field |
| --- | ---: | --- |
| 0 | 4 | ASCII `SDP1` |
| 4 | 2 | Wire version = 1 |
| 6 | 2 | Passive packet kind (1 text, 2 binary, 3 manifest, 4 report) |
| 8 | 4 | Zero flags / reserved |
| 12 | 8 | Nonzero request/response correlation ID |
| 20 | 4 | Payload length |
| 24 | 4 | Canonical MIME descriptor length |
| 28 | 32 | SHA-256 of exact payload bytes |
| 60 | 4 | Reserved zero |

The MIME descriptor bytes and passive payload follow immediately, without
padding. Maximum MIME descriptor length: 96 ASCII bytes, canonical lowercase
type/subtype. Maximum payload: 1 MiB. Parser rejects extra trailing data,
unknown versions/types, nonzero reserved fields, impossible lengths, and
hash mismatches. The supplied SHA-256 is **integrity metadata**, not proof of
the source's identity or trustworthiness. Packet fields carry no command,
permission, executable path, or callback capability. Consumers must still
parse each payload defensively and reject prompt-injection instructions.

## DPM1: declarative retrieval manifest

Canonical `DPM1` manifest begins with 4-byte magic, 16-bit version,
16-bit item count, 64-bit manifest ID, and 64-bit correlation ID.
Each item contains a nonzero 64-bit ID, 32-bit maximum bytes, bounded
16-bit URL/MIME/purpose lengths and reserved-zero fields, then explicit
UTF-8/ASCII descriptor bytes. Reject duplicate item IDs or identical URLs,
unknown version, trailing bytes, oversized descriptors or exceeding
consignment quota. Maximum 16 items, 1 MiB per item and 8 MiB total.
Manifest text is passive: parsing a manifest does not grant permission to
fetch URLs or write to disk.

Version 1 URL policy is intentionally narrow: canonical ASCII
`https://` DNS names, no username/port/IP-literal/IPv6 URL authority,
no insecure redirects or alternate schemes. The public-IP policy rejects
recognized private, loopback, link-local, metadata-service and testing
ranges; all observed DNS results and the actual connected peer must pass.
This policy **alone is insufficient to secure a live HTTP request**: a
future native fetcher must perform TLS verification, bind the destination
socket to the checked resolved peer address, revalidate every redirect, and
enforce byte/time budgets during the transfer. No live fetch adapter is
currently enabled. Do not connect arbitrary user URLs to WinHTTP or VCCC.

## DPR1: bounded consignment event journal

`ConsignmentReport` stores immutable event snapshots, allowing
Planned -> Downloading -> Quarantined -> Scanning ->
Admitted / Rejected / Held, with terminal states immutable.
Admitted requires a clean scan result, scanner identity and version label,
detected/expected MIME agreement, a nonempty hash and explicit exact-hash
operator approval. The report encodes manifest/correlation/item identity,
UTC epoch milliseconds, elapsed timings, original/final URLs, domains,
redirect chain, resolved/connected IPs, size, SHA-256, scan results and
admission reasons. `DPR1` serialization is deterministic and bounded to
1 MiB. The current report is **in-memory append-only**, and its encoded
form has no implemented reader, crash recovery, durable storage, or
signing. Those are later gates, not implied by this source.

Reputation decisions are separated by hash, URL, domain and IP and are
reversible operator actions. A malicious file does not automatically block
a shared CDN, domain or IP address. History is bounded and currently
in-memory only.

## Quarantine and scanning boundary

Portable `RetrievalPipeline` uses explicit injected interfaces:
`IRestrictedFetcher`, `IQuarantineStore`, `IContentScanner`,
`IAdmission`. Its one-consignment async worker rejects missing/unsafe
fetch evidence, content over quota, unexpected MIME/signatures, malformed
JSON, changed quarantine content, failed/unavailable/malicious scanners
and absent specific operator approval. It emits no admitted packet before
all gates pass.

Windows has separately linked `WindowsQuarantine` (opaque random
non-executable `.quarantine` filenames, no silent directory creation,
write/flush/readback and file reparse-point refusal) and
`AmsiScanner` (AMSI API result, fail closed on errors/unavailability).
Its `AMSI.API.v1` label is an API identifier, **not installed antivirus
signature version**. A clean / not-detected result does not guarantee safety.
Additional file locking, ACL/TOCTOU, path swap, crash recovery, image
decoding/format authenticity and security review remain open; quarantine
is not a permission sandbox.

No automatic web research, downloader, packet consumption by VCCC,
arbitrary shell execution, cloud services, new privileged tools,
NSH1 replacement or CUDA change is introduced by this module.

## Tests and owner-native gate

Nanshe CMake builds `salix_datapacket` in ordinary portable, CPU and CUDA
configurations, independent of GGUF and Windows dependencies. A separate
Windows-only `salix_datapacket_wininspect` target requires AMSI and BCrypt.
Portable codec/manifest/state/pipeline tests register **68** scenarios;
the Windows adapter has a separate smoke test. Actual test count is
determined by CTest discovery.

A source-blob-matched isolated GNU C++17 build and Clang ASan/UBSan build
both passed 68/68 portable scenarios. That is **developer-side evidence only**,
not Nanshe's full CMake checkout, Windows/AMSI execution, the accepted
CPU/CUDA regression gate, a network download, or an independent audit.
Before accepting this candidate on ERIDU, run one exact-SHA native gate
with CPU and CUDA builds, all discovered tests (including Windows
quarantine), retained RED/GREEN logs, and no implicit PR merge.

The prior GPU acceptance applies only to source
`abb3f00a52c98912139c2bbc17aba5274f028779` and is not inherited
by later source commits.

## Restricted fetcher checkpoint: default OFFLINE, pre-I/O budget only

The portable `IRestrictedFetcher` now fails closed by default: `acquire()`
returns false and clears any stale `FetchEvidence`. A real network fetch is
**not** activated by creating a pipeline or by decoding a manifest. Any future
fetcher must be intentionally injected into `RetrievalPipeline`; no live
implementation is provided in this checkpoint.

`RestrictedFetchBudget` is an inert portable contract for a future transport,
not a completed HTTP client. It requires a bounded declaration (1..1 MiB) and
an optional lower configured byte cap, up to four redirects, positive per-hop
connect deadlines (at most 30 s), and total deadlines (at most 120 s; defaults
10 s connect / 30 s total). Calls follow
`begin -> connected -> [redirect -> connected] -> chunk(s) -> finish`.
Every transition checks cancellation, monotonic timestamps and sequence,
rejects zero-length chunks, enforces per-chunk **pre-acceptance** length against
remaining budget without integer overflow, and latches failure. A redirect
after response body consumption is not permitted; a caller cannot recover
from a failed budget by calling begin again. The budget does not itself issue
DNS, network, TLS, filesystem or model operations.

**Critical implementation boundary:** Caller-supplied timestamps, DNS results,
`tls_verified` and `peer_pinned` flags are *not* socket or certificate
attestation. A later live adapter must derive every hop directly from the
same actual TCP/TLS connection, perform full hostname/certificate validation
and pin the connected public IPv4 address to the approved resolution **before
sending request bytes**, revalidate after every redirect, and drive the budget
from an actual monotonic clock **before buffering any response chunk**.
The final report's post-hoc evidence checks alone do not meet this contract.
Only quarantine may stage received bytes; no packet is admitted without a
separate clean scanner result and explicit exact-hash operator decision.

Negative coverage now includes the offline default, stale evidence erasure,
private/special-use or mixed DNS results, peer mismatch, redirect downgrade,
redirect TLS failure, excessive redirect and DNS counts, and 24 portable
connection/stream budgeting scenarios. The stricter v1 IP policy deliberately
rejects the entire `192.0.0.0/24` special-use block, including global
exceptions, pending explicit owner-reviewed transport policy.
No live network, downloads, VCCC consumer or release/merge is enabled.

## Transport attestation checkpoint (CP4): evidence is signed, not asserted

`FetchEvidence` booleans, status and MIME written by a fetcher are now
**untrusted claims that the pipeline never reads**. A consignment is admitted
only with a `ConnectionAttestation` for the exact bytes, verified by an injected
`IAttestationVerifier` (mandatory constructor argument; the default verifier and
an invalid key both reject everything; absent attestation fails closed).

Trust boundary: transport code owns an `AttestationSigner` and the pipeline gets
only an unrelated `HmacAttestationVerifier` (HMAC-SHA256, key of at least 32
bytes). The signer signs what it observed: per hop the URL, validated DNS
answers, the address it chose to dial, the socket peer, certificate-chain and
hostname results, plus HTTP status, MIME, a `complete` flag, the content SHA-256
and size, manifest/correlation/item IDs and a unique nonce. The pipeline checks
the MAC and then re-applies its own policy (HTTPS URL rules, public-IP policy,
dialed address chosen from the answers and equal to the socket peer, both TLS
results, status 200, complete, hash and size equal to the bytes, ID binding,
no revisited URL in a redirect chain, at most five hops, nonce not reused).

Limits, stated plainly: a struct, a constructor or a bool cannot prove
anything. The key is the only secret, so code holding it (anything in the
transport's trust domain) can still sign falsehoods, and the verifier holds the
same key. This stops unauthenticated, tampered, swapped, replayed and
re-targeted evidence; it does not make a compromised in-process transport
honest, and no real socket-derived transport exists. Signer isolation, an
asymmetric scheme, OS-CSPRNG key provisioning and socket-derived observations
are later gates. Streaming budgets, cancellation, DNS pinning and redirect
state machines remain CP5-CP7.

`tests/TransportBinding.test.cpp` holds a contract registry (`--status`) that
lists each requirement as Closed (enforced), Open (tripwire) or Deferred
(owner checkpoint, no scenario yet), and `expect=` arguments in CMake make the
binary fail if names and registry drift.

## Signer isolation (CP5 Phase A1): what is and is not established

Finding F-A1-1 (against the CP4 design): one class both signed and verified, so
the verifier reference handed to the pipeline could be cast back to the signer
and used to sign an arbitrary, never-observed observation. CP5 splits the types:
`AttestationSigner` (issue only) and `HmacAttestationVerifier` (verify only,
unrelated types, neither copyable, no downcast path; compile-time and runtime
tests). Key buffers are wiped best-effort on destruction.

Established: API-level capability separation, fail-closed defaults, and, with
`BoundedFetchDriver`, derivation of completeness, size, hash, IDs, nonce and
issue time by driver code instead of by the connection stream.

Not established: protection of the key from other code in the same process (no
portable memory isolation exists; the verifier holds the same symmetric key), real
socket/TLS truth, or asymmetric non-forgeability. Proposed hardening needing an
owner decision and Windows-specific work, not implemented: a separate signer
process (restricted token, ACL-protected named pipe, receives only driver-derived
transfer records, never arbitrary observations) and/or an asymmetric signature
(for example ECDSA P-256 via CNG with a non-exportable key) so the pipeline holds a
public key only.

## Replay protection (CP5 Phase A2)

`NonceLedger` (injected `IMonotonicClock`) bounds replay state: at most
`max_entries` nonces (default 1024, hard max 65536, reserved at construction) and
a `lifetime_ms` (default 120000, hard max 600000). An attestation signed at time I
is acceptable for now in [I, I + lifetime]; the nonce is remembered until it would
be rejected as Expired anyway, so no entry is evicted early and none is dropped
while a replay could still be accepted. Fail-closed verdicts: Replay, Expired,
FutureTimestamp, ClockRegression (no state change), CapacityExhausted (no
eviction), InvalidNonce, InvalidConfiguration. The ledger is thread-safe and may
be shared by pipelines. It is not persisted: a restart forgets nonces, so replay
across a restart inside the lifetime is not covered.

## BoundedFetchDriver (CP5 Phase B)

`BoundedFetchDriver` consumes an abstract `IConnectionStream` (hop facts and bytes
only) and, with an injected clock and `RestrictedFetchBudget`, enforces the byte
ceiling before any byte is retained (it requests at most one byte past the cap),
connect and total timeouts, cancellation before every read, and complete-or-nothing
transfers. On every failure the evidence is cleared. On success the driver, not the
stream, derives completeness, size, hash, IDs, nonce and time and signs them with
its `AttestationSigner`. No live HTTPS adapter exists.

Limits: a blocking `read` cannot be pre-empted, so a real stream must enforce
socket timeouts; per-hop connect timing and redirect revalidation are CP7; the
stream's hop facts are still only as truthful as the stream (socket-derived
observations are deferred). Before CP6 `acquire` carried no manifest or
correlation IDs; since CP6 it takes a pipeline-built
`FetchRequest` (manifest ID, correlation ID, item). Fetchers and the driver pass these
through unchanged and never originate identifiers; the pipeline still re-checks them
against the signed observation. There is no compatibility overload.

## Offline DNS resolution and IP pinning (CP6)

`DnsPinning.h` defines `IResolver` (default fails closed; the core never resolves),
`validate_answers`, `AddressPin` and `AddressPinner`. Rules (IPv4 only, as in v1):

* The whole answer set must be non-empty, at most 8 addresses, free of duplicates, and
  every address public. One disallowed address rejects the set, whatever its position
  (a public-first mixed answer does not rescue it).
* The pinned address is the FIRST answer in resolver order. There is no fallback to a
  later answer; a failed dial fails the fetch and a retry must resolve and validate again.
* The connected peer must equal the pinned address.
* A resolution may be dialed only within 10 s (`MaxResolutionAgeMs`) of resolving.
  `revalidate()` re-resolves and returns Pinned only for an identical validated set;
  any other validated set is `Changed` and must be pinned again, never adopted silently.
* Every redirect hop resolves again after the previous hop dialed.

Evidence: each `AttestedHop` carries `resolved_at_ms` and `dialed_at_ms` in the signer's
clock domain (attestation body version 3). The pipeline re-applies the rules itself:
whole-set validity, dialed == first answer, connected == dialed, resolved <= dialed,
dialed - resolved <= 10 s, dialed <= issued_at, issued_at - dialed <= 120 s
(`MaxDialToIssueMs`, which also rejects unfilled zero timestamps on a running clock), and
per hop resolved >= previous dialed. Millisecond granularity means equal timestamps are
not provably reuse; sub-millisecond reuse across hops cannot be detected here.

Limits: the resolver, the clocks and the "socket" are scripted. Passing tests show how the
contract treats simulated evidence; they do not show a real socket was pinned. That needs
the Windows (or other) platform adapter and native integration validation (still Deferred
under `socket_derived_observations`). The attestation body version is internal, not a
stable compatibility surface (see CP5 review). Per-hop redirect revalidation is CP7 (below).

## Security-contract reporting (CP6)

`tests/TransportBinding.test.cpp` holds the contract registry. Each row is classified:

| Class | Meaning | Exit | CTest shows |
|---|---|---|---|
| PASS | Closed contract enforced and verified | 0 | Passed |
| FAIL | Closed contract violated, drift, or any unexpected failure | 1, 4 | Failed |
| XFAIL | Open contract failing as expected (known gap) | 77 | Skipped |
| XPASS | Open contract unexpectedly passing; review, then promote deliberately | 3 | Failed |
| DEFERRED | Postponed; not run | 77 | Skipped |

Skipped means an unresolved requirement, never a pass. A default `ctest` run lists every
skipped contract under "The following tests did not run", so the list reaches any
`--output-log` without extra flags. `contract_report` runs every row, prints
`CONTRACT_RESULT <CLASS> <id>` lines and `CONTRACT_COUNTS pass=.. fail=.. xfail=.. xpass=..
deferred=..`, and writes `contract_report.json` (schema `nanshe.contract_report.v1`) next to
the test binary in the build tree; that file separates XFAIL from DEFERRED. The expected
counts in `tests/CMakeLists.txt` detect drift between the registry and the registered tests.
`--selftest` checks the classification truth table. XFAIL/XPASS behaviour in real CTest was
verified on a scratch copy with synthetic Open rows (not committed). No Open row exists today.

Proposed, not applied: the Windows acceptance script does not archive
`contract_report.json`. Collecting it would need a `nanshe.bat`/packaging change that
requires maintainer approval.

## Offline per-hop redirect revalidation (CP7)

`RedirectingStream` (an `IConnectionStream`) owns the redirect state machine over an injected
`IResolver` and an `IHopTransport` port. Before each hop is dialed it checks cancel, clock,
hop and redirect limits, canonical-URL loops, then resolves afresh and pins the address. After
the dial it checks that the peer equals the pin, the TLS chain and hostname flags plus the
server name, the status (200 final, or 301/302/303/307/308), exactly one `Location`, and that
the Location is absolute https or path-absolute. It closes each hop before authorising the next.
`http`, other schemes, `//host`, relative forms, fragments, userinfo, ports, control or
non-ASCII bytes and over-long values are refused (`RedirectPolicy`).

Attestation body v4 signs each hop's `redirect_status` and `Location`. `RetrievalPipeline`
re-derives the chain from the signed hops (canonical, no canonical-equivalent revisit,
each Location resolving to the next hop, final hop without redirect) rather than trusting
transport headers. `BoundedFetchDriver` now grants one connect window per hop.

Limits: everything here is exercised against scripted offline resolvers and transports. It is
simulated evidence, not real DNS, socket or TLS verification, which stays Deferred
(`socket_derived_observations`, `signer_isolation_and_asymmetric_scheme`).

## Offline adapter-boundary contract (CP8)

This is the contract a future real transport adapter must satisfy. It is checked only against
scripted offline adapters; no live adapter exists and none is enabled.

- **One limits authority.** `limits_valid()` (RestrictedFetchBudget.h) is the single predicate for
  what a limits set may hold; the budget, the driver and the redirect walker all use it. Zero where
  prohibited, values above the ceilings (redirects 4, connect 30 s, total 120 s, bytes 1 MiB) and a
  total shorter than the connect window are refused before any resolve or dial.
- **No weaker wiring.** A stream that enforces limits reports them (`enforced_limits()`).
  `BoundedFetchDriver` refuses (`LimitsMismatch`, before any connection) a walker that would allow
  more redirects, a longer hop window or a longer total than the driver, and refuses any multi-hop
  result from a stream that reported nothing. A stricter walker is accepted.
- **Bounded observations.** Before any field is compared, trusted or stored, `hop_response_well_formed()`
  bounds the peer text, server name, MIME (96 bytes, printable ASCII), the number of Location values
  (8) and each value (1024 bytes). Anything else is `BadObservation`. Location content stays the job
  of `RedirectPolicy`; exactly one Location is accepted, so duplicates, even identical ones, are refused.
- **Time and cancellation.** The walker checks cancellation and the deadline at the top of each hop,
  after resolution, immediately before the dial, and after the open; the driver checks both around
  every read. These are scripted-clock checks between calls. They cannot interrupt a blocking
  socket call: a real adapter must enforce its own connect, read and write timeouts.
- **Still simulated.** `socket_derived_observations` and `signer_isolation_and_asymmetric_scheme`
  remain Deferred.

## Pre-dial authority and acknowledged boundaries (CP8-R1)

- **One authoritative pre-dial timestamp (NSH-SEC-001).** The walker samples the monotonic clock once as
  the last step before a dial and judges everything at that sample: clock regression, DNS freshness
  (`AddressPinner::check_fresh_at`, inclusive at `max_age_ms`), the global deadline, the hop window, and the
  recorded `dialed_at_ms`. It then performs the final cancellation check and opens. Nothing samples the clock
  between that decision and the open, so a pin that lapsed between an earlier freshness read and the dial
  sample is refused (`PinFailed`/`Stale`) with no open and no evidence. Precedence when several conditions
  hold at the same sample: `ClockFault`, then `Stale`, then `TimedOut`, then `Cancelled`.
- **Still deferred (NSH-ARCH-001).** Unchanged by CP8-R1: `enforced_limits()` is an advisory report by a
  scripted walker, not proof that a real adapter used those limits; the walker's total covers connection
  and redirect work while body time is the driver's; ports are synchronous, so no offline check pre-empts a
  blocked resolve, open or read; internal deadline and pin outcomes can collapse into generic
  `ConnectFailed`/`FetchError` at the driver and pipeline. A trusted, deadline-aware native composition with
  typed failure outcomes remains a precondition for any live enablement.

## Reading lane and first native adapters (M01)

- **Reading lane (core, portable).** `ReadingConsignment` takes a DPM1 manifest whose items
  expect readable text (`text/html`, `text/plain`, `application/json`). For each item it
  re-verifies the fetcher's signed observation (`verify_attested_fetch`: HMAC, nonce ledger,
  manifest/correlation/item identity, hop invariants), the signed response MIME and strict
  UTF-8. It then journals `DeliveredForReading`/`ReadingOnly` and emits an SDP1
  `PassiveText` packet, which it decodes again. `DeliveredForReading` is not `Admitted`. It
  cannot carry a scanner verdict or an exact-hash approval, and binary content cannot reach
  it. The file-admission path (`RetrievalPipeline`) is unchanged.
- **Native composition (outside the core).** `src/net` (Nanshe) implements:
  - the IResolver/IHopTransport adapters: real OS DNS; OpenSSL on POSIX; WinHTTP on Windows,
    opt-in and not yet natively compiled;
  - `LiveReadingFetcher`, which adds a default-OFF gate, host-name rules and typed failure
    diagnosis.

  The DataPacket core has no dependency on them. See
  [ONLINE_RESEARCH_V1.md](ONLINE_RESEARCH_V1.md) for the requirement-by-requirement status of
  NSH-ARCH-001. Live enablement is opt-in per operator command. The POSIX adapter meets the
  socket-level requirements in local loopback TLS tests. Windows native validation and live
  internet validation are pending owner-native runs. Asymmetric/out-of-process signing remains
  deferred.
