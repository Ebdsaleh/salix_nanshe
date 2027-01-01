# AP1 required scanning • nanshe.scan/1

Core enforces clearance separately at each end of the authenticated local
exchange. A Windows adapter and its trusted scanner service must supply
real observations. No such service, signing secret or malware engine ships
in this change. B04's simulated approval remains a separate development
option. The fixture below is for integration tests only.

## VCCC pair contract

1. Build both actors against the same pinned Core source and configuration.
   Retain the [AP1](AP1.md) prerequisites, private roots, reviewed local
   picker, explicit per-order confirmation, offline launch, supervisor,
   verified executable pins, session and prior conversation pin. These are
   still non-shipping builds behind NANSHE_DEV_LOCAL_TEXT (default OFF).
   Never send a disk path, open a second copy from disk or restore consent.
2. Define the C++17 adapter target in the parent project before adding this
   integration directory. Set all three CMake variables in its scope.
   * `NANSHE_AP1_SCANNER_TARGET` names an existing trusted link target.
   * `NANSHE_AP1_PROVIDER_ID` is a fixed 1–64 byte label from [A-Za-z0-9._-].
   * `NANSHE_AP1_PROVIDER_KEY` is the provisioned P-256 public point X || Y,
     two 32-byte big-endian fields as 128 lowercase hex characters.
   Omitting all three leaves mode 2 closed. Partial configuration fails the
   build. Link the sender to `Nanshe::ProcurementAP1`. The same verifier
   uses BCrypt on Windows and OpenSSL 3 Crypto on Linux. Only Core implements
   installedScanTrust. The application, manifest and adapter cannot supply
   a per-request trust key. Rebuild and re-pin the pair for key rotation.
3. Inspect `nanshe-packet --describe-ap1-scan` on the pinned executable.
   Check contract, mode 2, policy, configured, provider and pin_sha256 (SHA-256
   of raw X || Y, lowercase hex). The readback reports production=false.
   A configured key says nothing about service health or a scan outcome.
   Refuse an absent, unrecognised, fixture or mismatched provider in real use.
4. For required scanning set both `win::Options::attachments` and
   `requiredScan`. The DLL export `resident_ap1_scan_v1` takes the same
   arguments as `resident_ap1_v1` and uses the same A control with bytes AP1.
   Direct launch selects `--windows-resident-ap1-scan` or `--resident-ap1-scan`.
   Set sender `Channel.policy.requiredScan = true`, retain enabled,
   confirmed and the deadline/Stop callback, set `Order.policy = ap1::scanPolicy`
   and use the existing Exchange. Keep I/O interruptible throughout admission.
   Both sides must explicitly opt into APC1 mode 2 and APM1 policy
   `local-scan-text-v1`. Selection echoes the offer and binds the policy
   digest. Mode 1 is exclusively `local-dev-text-v1`, decision 1, scanner
   flags zero. Reject mismatch. Never retry in development mode.
5. Keep all legacy DPM1/DPR1 encodings and the AP1 order, report, receipt,
   prompt, proof, Final and Ack sequencing. No new SDP1 frame is needed.
   Use the authenticated Abort during intake and normal cancellation during
   inference. Preserve failed or unknown outcomes without auto-retry.

## Trusted local adapter

Implement only `ap1::beginProviderScan` and a `ScanJob` as declared in
[Scanner.h](../../src/datapacket/procurement/Scanner.h). Begin receives an
owned request, a shared immutable copy of the exact snapshot and an absolute
steady-clock deadline. A null job means unavailable. Poll returns nullopt
only while pending, then one complete claim. Begin, poll and destruction
must be nonblocking. Destruction must cancel outstanding work and arrange
bounded worker retirement. Never retain input beyond the job.

The adapter is trusted code. Core checks expiry around calls but cannot
preempt a blocking in-process function. The Windows owner must isolate the
engine in a supervised, locally authenticated worker with enforced expiry,
bounded IPC, no ambient file or network authority from the packet, and
confirmed cleanup on disconnect. Only the protected scanner service may
use the signing key. It must independently hash and count the actual bytes,
scan exactly those bytes, measure start and finish, identify the actual
engine and signature database and sign its own observations. Never sign a
caller-supplied status. An API version, a process exit code or a missing
definition date cannot establish clearance.

Use `scanRequestBytes` and `scanSigningBytes` for canonical encoding.
The field order below uses fixed raw bytes, unsigned little-endian u64
counts and Unix milliseconds. A label is one u8 length and 1–64 ASCII
bytes from the provider alphabet. All hashes are SHA-256.

| Record | Concatenated fields in order |
| --- | --- |
| SQR1 (117 bytes) | ASCII SQR1, actor u8 (0 sender, 1 receiver), manifest digest 32, item ID 16, target digest 32, random challenge 16, size u64, issued u64 |
| SVE1 | ASCII SVE1, verdict u8, hash of SQR1 32, target digest 32, size u64, started u64, completed u64, definitions timestamp u64, provider label, engine label, signature database version label |
| Signature | ECDSA P-256 with SHA-256 over SVE1, fixed raw r then s, 32 bytes big-endian each |

The two version labels plus the joining '+' must fit 64 bytes. The
manifest digest binds the full frozen order, consent, question, session
epoch, correlation, profile and prior history. Both actors get fresh
challenges. Require issued ≤ started ≤ completed ≤ observed time and
definitions no later than start and at most 24 hours old at verification.
The entire set gets at most 3 seconds per actor from its first scan, within
the original intake and transport deadlines. Poll cadence is 2 ms. Keep
the original bounds of 8 local passive UTF-8 files, 256 KiB each, 1 MiB
total. The model's separate full-context fit remains mandatory.

## Decisions, custody and presentation

| Verified provider verdict | ACR1 projection | Admission |
| --- | --- | --- |
| 1 clean | Clean, decision 2, executed and clearance set | Only after every local item passes and the complete set rehashes |
| 2 malicious | Detected, MALWARE | Rejected |
| 3 unavailable | Unavailable, SCAN_UNAVAILABLE | Held |
| 4 error | Error, SCAN_ERROR | Held |
| 5 suspicious | Inconclusive, SCAN_ERROR | Held |
| 6 timeout | Error, TIMEOUT | Held |
| 7 cancelled | Error, CANCEL | Cancelled |

Missing providers are unavailable. Invalid, stale or incorrectly bound
statements fail closed. Error and unavailable projections never assert a
completed inspection. Signed negative observations remain local evidence.
A peer's row is descriptive and cannot grant access. The picker scans before
offering any cargo. Core verifies the sealed set, quarantines in bounded
memory, runs its own scans and consumes a single-use admission before model
access. On partial failure retain the failed row, prior observations and
explicit exclusions for the remaining items. Stop cancels the set. A crash
can leave an unresolved order. Do not infer delivery or repeat inference.

JEV1 ScanStart links the request hash. Scan and Decision link the SHA-256
of the private SEV1 record. The bounded .scn sidecar holds up to eight
records of at most 2048 bytes each under the existing custody quota.
Each contains ASCII SEV1, SQR1, then only for a verified statement the raw
key fingerprint, SVE1 and signature, followed by local observed time u64
and reason label. Never store cargo in this record. Journal::scanRecord
requires the exact terminal pin, binding, actor, manifest and item. Readback
verifies custody integrity, grants no authority and never resumes a job.
Retain the provider public key separately for historical signature checks.

Display scan, transport, full model-context inclusion and conversation
commit independently. Preserve attribution, presentation of untrusted
text, output limits, request identity and existing proof verification.
Never represent development approval or a signed test fixture as malware
clearance. Even a genuine clean verdict is specific to bytes, engine,
definitions and scan time.

## Linux developer reproduction

From the product root, use the AP1 build above with OpenSSL 3, then run
the focused group and the isolated signed process test. No provider
installation or online access is required.

~~~sh
set -e
b=$(mktemp -d)
cmake -S integration/nsh2_sdp1 -B "$b" -GNinja -DCMAKE_BUILD_TYPE=Release -DNANSHE_ENABLE_LLAMA=ON -DNANSHE_DEV_LOCAL_TEXT=ON
cmake --build "$b" --parallel 4
ctest --test-dir "$b" -R '^sdp1[.]ap1[.]' --no-tests=error --output-on-failure
python3 -B integration/nsh2_sdp1/scan_fixture/run.py "$(mktemp -d)"
~~~

The separate test build uses a disposable key, four fixed synthetic inputs,
test-only executable names and synthetic weights. Its signed claims exercise
verification, two independent scans, denial before prompting, cancellation,
budget refusal and uncommitted output. No antivirus, answer quality or
Windows/CUDA acceptance is implied. VCCC must independently verify the
production worker's real engine identity, definitions freshness, protected
key custody, timeouts and cancellation before any native readiness request.
