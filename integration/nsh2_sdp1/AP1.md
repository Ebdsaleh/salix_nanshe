# AP1 v1 • development-only local snapshots

For B05 required scanning, use [nanshe.scan/1](AP1-SCAN.md). The simulated
mode below is a distinct, non-production policy. There is no automatic fallback.

Use only on a jointly pinned, supervised local pair. Ordinary NSH2 stays unchanged.
The private normative record layout is in VirtualCompany commit
`38591c04f2bea86440e98b94172f14c33da1d6b3`, package
`docs/salix_nanshe/playbooks/2027-01-01-SDP1-PROCUREMENT-CONSIGNMENT-PLAYBOOK-B01/`,
documents 02 and 03. This document freezes the Core binding. See
`../../src/datapacket/procurement/Golden.txt` for 17 complete frame vectors plus
one JEV1 record. The last frame is an alternative abort. The proof fields in
the vectors are codec fixtures and carry no inference authority.

## Developer reproduction

From the Nanshe root on Linux, use an empty build directory. Use CMake 3.22+
with a C++17 compiler, Python 3.9+, the pinned llama.cpp tree, and the host's
OpenSSL Crypto library for streaming model hashes. No downloads or live web.
Optimisation is independent of shipping eligibility. The development option is
OFF by default and the development configuration refuses installation.

~~~sh
set -e
b=$(mktemp -d)
cmake -S integration/nsh2_sdp1 -B "$b" -DCMAKE_BUILD_TYPE=Release -DNANSHE_ENABLE_LLAMA=ON -DNANSHE_DEV_LOCAL_TEXT=ON
cmake --build "$b" --parallel 2
ctest --test-dir "$b" -R '^sdp1[.]ap1[.]T' --no-tests=error --output-on-failure
python3 -B integration/nsh2_sdp1/ap1_demo.py "$b/nanshe-packet" "$b/ap1_sender_fixture"
ctest --test-dir "$b" --no-tests=error --output-on-failure
~~~

The fixture owns generated snapshots, never a path-based attachment importer.
A separate C++ sender uses the same library that the client will link.
The Python supervisor alone owns the credential-checked sockets. The tiny
untrained GGUF always answers Z. Success proves actual llama.cpp prefill,
source coverage, EOG, receipt settlement and history behaviour only.

Where an independently approved trained Qwen4 model and its exact digest are
already available, run the separate Linux CPU source-marker trial. The
arguments identify the **model**, never an attachment.

~~~sh
python3 -B integration/nsh2_sdp1/ap1_demo.py "$b/nanshe-packet" "$b/ap1_sender_fixture" --trained "$APPROVED_QWEN_GGUF" "$APPROVED_SHA256"
~~~

This checks an ordinary no-file control and two fresh marker pairs. It
requires labelled function and reference values before ACK. Failure must be
retained. The trial does not qualify CUDA, VCCC, musical analysis or general
answer quality. No Windows owner run is requested.

## VCCC import and operator authority

Use the pinned Core checkout as the existing integration subdirectory once.
Set `NANSHE_DEV_LOCAL_TEXT=ON` and `NANSHE_ENABLE_LLAMA=ON` before that
subdirectory. In the current VCCC Linux developer project the latter needs
`VCCC_TEST_STARTUP_V1=ON`. Link the sender to `Nanshe::ProcurementAP1`
(target `procurement_ap1`), include `AttachmentSession.h` and keep the existing
packet and launcher targets. No second codec or extension registry. Windows
uses the existing account-only pipes, Win32 security helpers and BCrypt.
Default Windows native discovery keeps its existing inventory. Do not
substitute this development build in the production evidence workflow.

1. Require the operator to enable local development mode and affirmatively
   select **Send with files** per attempt. Display **Development approval ·
   not malware scanned**. Explain that the call is self-contained, quoted
   material can enter ordinary chat history, and the current ordinary model
   must retire before an attachment launch. Never arm by Enter, restore,
   retry, model output or a received flag. Record pre-negotiation cancellations
   against the private draft attempt. On failure retain and disarm VAF1.
2. Verify both executable pins before launch. Use the existing supervised
   long-form launch with Qwen profile, governed resource and device settings,
   chat, offline, and a nonzero generation wall. Set `win::Options::attachments`
   for this one launch. The optional DLL export `resident_ap1_v1` has
   `resident_longform_v1` arguments. DLL operation A takes exactly three bytes
   AP1 instead of N or M. Direct launch selects `--windows-resident-ap1`
   or Linux `--resident-ap1` with one channel. No probing or downgrading.
3. Retain Hello/Caps 65536, 4082, 0x30 and verified Session, including peer
   PID, worker instance and nonce. Send supplied Context if required. Use
   `Peer{session, key, privateDirectory, priorPin(pin)}` with the actual 48
   Session bytes, the 32 lowercase ASCII hex key of the selected conversation,
   and the exact authenticated snapshot digest. The new pin hashes empty
   bytes. Use separate private roots for the two actors. Never log private
   digests or payloads in public telemetry.
4. Construct a single-use sender `ap1::Exchange(channel, peer, false)`.
   The channel exchanges complete interop::Frame values with the existing
   pack/unpack functions. Verify OS identity and transcript on every read,
   limit the AP1 record to 24 + 32768 bytes, enforce 5 s read idle and the
   earlier protocol deadline. Supply OS randomness via fresh(), positive
   local policy and a check() that throws ap1::Error on timeout before Stop.
   A clean channel or valid digest alone grants no permission.
5. Supply a fresh nonzero random 16-byte message, order, grant and item IDs.
   Pass owned, frozen VAF1 bytes, unique opaque sources, safe basenames,
   exact sizes, SHA-256, formats and private origin attestations to
   `beginSend(order, snapshots, origins, question)`. No reopening paths.
   Persist picker evidence bound to each digest privately. Require regular
   single-link local files, no reparse, archive, internet provenance, missing
   origin or restored consent. No real scanner fallback. A compromised
   supervised client cannot be detected from text bytes alone.
6. After Transported only, recheck Stop, expiry and the frozen draft.
   Before Prompt use abort(), then retire. Otherwise issue the unchanged
   Prompt with the exact question. Receive Accepted and call
   `verifyAnswer(ticket, Model{modelDigest, context, ceiling, cuda})` before
   accepting Body or Final. Use the trusted output ceiling, or the context
   ceiling for automatic selection. While receiving AP1 frames, process any
   intervening ordinary CancelAck on the ordinary lane. After Prompt always
   use normal ticket cancellation. Never retry a partially sent order.
7. Validate the ordinary body, typed Final, identity and positive end. Call
   output(final) with the 80-byte payload before ACK. A negative receipt has
   no proof and cannot accompany a successful answer. Send ACK and close the
   writing direction. Record ack(), verify Done, process retirement, exact
   history readback and local save before finish(committed). Windows still
   requires the R release on control (DLL operation D). On uncertain
   settlement drop the exchange, retain the staged selection, reconcile the
   immutable pin and receipt, and never resend to discover status. Clear only
   the unchanged, matching selection after confirmed commit.

## Wire and inclusion

The extension uses request 2, independent contiguous nonwrapping sequences
from zero in each direction, and one SDP1 PassiveBinary application/octet-stream
per frame with chat correlation. Frame IDs 32/33 exchange APC1 offer/selection
before any order. Selection echoes the validated local profile exactly with
a server epoch, SHA-256 of the offer body and SHA-256 of ASCII
`local-dev-text-v1`. The profile hash covers concatenated offer and selection
bodies. Untrusted values can never enable the mode.

Send 34 APM1, 35 ACR1 Offer, 36 ASG1 segments and 38 AEN1. A 39 AAB1 Abort
is pre-Prompt only. All records bind to the job, message, question, peer and
manifest as in 02. The receiver sends a 35 ACR1 and 37 ARR1 pair for each
of Received, Quarantined, Admitted and Transported. Admitted here requires
DevelopmentApproved, NotRun and two false flags. Ordinary Prompt and Accepted
both keep sequence zero. One last pair carries Included or an explicit
negative state before the ordinary response. No AP1 previews or post-ACK
frames. Terminal and purge are local events. Legacy DPM1/DPR1 and VAF1 keep
their original bytes and meanings.

The transfer layer enforces eight files, 262144 bytes each, 1048576 total,
4096–16384 byte UTF-8 chunk limits, 264 segments, 16384 metadata bytes and
a maximum 30 s intake within the existing 10 s Prompt window. The mandatory
preflight refuses more than 4096 user bytes including framing and question.
The system is fixed and bounded by 512 bytes. The model may still refuse
after formatting and tokenization. No clipping or source substitution.

The stage digest covers LE32 system length, system bytes, LE32 user length
and user bytes. The coverage digest covers ordered item ID, S(16) ordinal
label, raw digest, LE32 user-stage byte offset and LE32 length. Offsets are
zero based. Receipt ranges are per-file half-open. The call ID is the first
16 bytes of SHA-256 over Session, manifest digest and LE64 ticket.
The proof requires the exact formatted stage, model digest, successful
evaluation of every input token, no uncertain batch, the admitted output
grant with a 16-token guard, and the selected backend. Input coverage does
not authorize a history commit. Lost ACK, inconsistent proof, invalid
packet, stale consent or damaged journal never permits automatic replay.
A subsequent ordinary launch restores only committed question/answer pairs.
