# Offline VCCC research consignments: Nanshe side (M1)

Nanshe can ask VCCC for research material and read what VCCC approves and delivers. The
exchange is offline, and nothing in it fetches, executes or grants authority.

VCCC owns approval, retrieval, quarantine and inspection. Nanshe owns the request, the
verification of a delivery, and staged reading over admitted items.

## Formats (VCCC's published contracts; Nanshe keeps its own implementation)

| Direction | Form | Source of truth |
|---|---|---|
| Nanshe → VCCC | `VCCC-RCM 1` manifest text, canonical form. Its SHA-256 is what the VCCC operator approves. | VCCC `research_consignment/manifest.cpp` (`dev@6ed2d30`) |
| VCCC → Nanshe | A delivery folder `consignment-<manifest>-<correlation>/`. It holds `item-<id>.sdp1` (one Salix DataPacket v1 per accepted item) and `report.sdp1` (an SDP1 report packet carrying `VCCC-RCR 1` text). | VCCC `coordinator.cpp` `report()` and packaging |
| Nanshe receipt | `NANSHE-RCA 1` acknowledgement text: outcome, error, fingerprint, and each item's status. It is printed and journalled only. VCCC has no consumer for it yet. | Nanshe |

NSH1 v1 is unchanged and does **not** carry consignments. No new wire protocol is added.

## CLI (`nanshe-research`)

```text
/request new PURPOSE
/request add local|https REF MIME [MAX_BYTES] [sha256=HEX]
/request propose | /request accept N        NEED lines from the last staged answer, as untrusted
                                            proposals; only an operator-accepted proposal is added
/request show | /request issue | /request list
/consignment import FOLDER [MANIFEST]       read-only; FOLDER and MANIFEST must be under --source-root
/consignment ack FILE                       read VCCC's ack-<m>-<c>.sdp1 (VCCC-RCA 1) as status only
/consignments | /consignment forget
--manifest FILE  --consignment FOLDER       the same, at start-up (one-shot use with --staged-ask)
```

## VCCC acknowledgements (`/consignment ack FILE`)

VCCC (dev@3c73867) writes one `outbox/ack-<manifest>-<correlation>.sdp1` per request: an SDP1
`ConsignmentReport` packet, MIME `text/vnd.vccc.rca`, holding canonical `VCCC-RCA 1` text.
Nanshe reads it strictly (exact canonical bytes, printable ASCII, verified SDP1 content digest,
kind, MIME, packet correlation, file name) and binds it to the ledger:

- `bound`: the manifest digest is one this Nanshe issued, the ids and delivery folder name
  agree, and, if that delivery was imported in this session, the acknowledged `report.sdp1`
  digest matches the bytes Nanshe verified;
- `unknown-request`: this ledger did not issue that manifest digest;
- `mismatch`: ids, file name, delivery folder, item count or report digest disagree.

An acknowledgement is VCCC's status statement. It admits nothing, changes no ledger state and
is not authentication; items are admitted only by importing the delivery folder.

**Receipt compatibility.** An `already-admitted` NANSHE-RCA 1 receipt lists no `admitted`
lines, as at test@869e6d7. Commit 96cba84 had started listing them again (because the verified
items are now returned for reading), which VCCC's receipt consumer correctly reported as
MISMATCH. The receipt is restored; the items are still returned for reading, and the console
labels them "previously admitted".

## Windows chat-tools (`nanshe-model-conversation --chat-tools MODEL ROOT [CHECKPOINT_DIR]`)

The same commands (`/add`, `/files`, `/forget`, `/staged`, `/show`, `/request ...`,
`/consignment import`, `/consignments`) are handled by the shared `nanshe_operator_session`
library, the code `nanshe-research` uses. `/ophelp` lists them. Differences:

- the source root is the `ROOT` chosen at launch; nothing outside it is read;
- the request ledger is RAM-only (replay detection lasts for this process); N1 option B is
  not extended to chat-tools;
- `/request issue` writes the manifest into `CHECKPOINT_DIR` when one was given (never into
  `ROOT`, never over an existing file), otherwise it is printed only;
- a finished staged exchange is recorded once in the conversation and mirrored into the
  checkpoint history exactly as the engine stores it, so `/save` stays consistent;
- Ctrl+C during `/staged` or `/consignment import` stops that task; the session continues;
- the NSH1 pipe, the worker queue, budgets and model selection are unchanged.

Status: builds and passes on Linux through the shared library tests. The Windows adapter
passed a syntax check against a Windows API stub only. MSVC build and real-model runs are
NOT RUN until the native acceptance command.

`/request issue` records the request in the ledger. **Nanshe never approves its own request.**

**Persistent request ledger (N1 option B).** Classification: developer-implemented; owner
option selection not established; final owner acceptance pending. (The owner's general
acceptance of B01 did not select an N1 option.) Without `--evidence` the ledger is RAM-only,
as before. With `--evidence DIR`, issued
manifests are written as `request-<id>-<correlation>.rcm`, and an append-only
`nanshe-requests.rcl` (`NANSHE-RCL 1`) records `issued` and `admitted` lines.

At start-up the ledger is reloaded:

- every manifest is re-parsed strictly and must match its recorded digest;
- an admission must follow its own issue;
- any inconsistency stops the CLI (fail closed).

Cross-session replay detection is conditional on that local ledger staying intact and
trustworthy. The ledger is a plain local file: it is not signed, not tamper-proof and not
rollback-resistant. An edit it can see stops start-up, but anyone who can write the evidence
folder can delete it or restore an older copy, and a deleted ledger is indistinguishable
from first use. Within one process, one admission per request and replay refusal always hold.
The ledger also binds a delivery without a manifest argument. Importing an already-admitted delivery in a later
session is idempotent: the ledger is unchanged, and its verified items are loaded again for
reading.

Without `--evidence`, the ledger lasts for the session only, and the CLI says so.

Admitted text items become passive sources for `/staged`:

| MIME | Becomes |
|---|---|
| `text/markdown` | Markdown |
| `text/plain` named `*.cpp` / `*.h` | C++ |
| Other text | Plain text |
| Binary (`image/png`, `application/pdf`) | Reported, never read as text |

Each admitted source carries its provenance: consignment, item, VCCC source key, digest,
approver and inspector.

## Intake checks (fail closed; nothing is admitted from a refused delivery)

1. **The delivery itself.** It must be a real folder: no symbolic links, only regular files
   named `item-<id>.sdp1` or `report.sdp1`, at most 17 files, with bounded sizes.
2. **The report packet.** `report.sdp1` must decode as a valid SDP1 ConsignmentReport,
   `text/plain`, and the payload must parse as strict `VCCC-RCR 1`. That means:
   - a fixed header order;
   - final item states only;
   - state and reason agree;
   - accepted items carry a digest;
   - detail and provenance lines follow their own item;
   - the summary counts match.
3. **Binding to the request.** The report must name a manifest SHA-256 that this Nanshe
   issued. Its manifest id must match, and the correlation must match in both the report and
   the packet. An approver must be present. The report must list exactly the requested items,
   in order, each with the same source key and MIME type. An accepted item must fit its
   requested size and match its pinned digest.
4. **Packets.** There must be exactly one packet per accepted item and none for any other id.
   Each packet must decode with the right kind, correlation and MIME type. Its payload size
   and SHA-256 must equal the report's ledger entry.
5. **Ledger.** Each issued request can be admitted once. Importing the identical delivery
   again gives `already-admitted`, and nothing new is admitted. A different delivery for an
   admitted request is refused as `replay`.
6. **Reading.** Transient failures are retried up to 3 times. The whole intake has a 30 s
   deadline and can be cancelled. Neither a timeout nor a cancellation changes the ledger.

**Outcomes:**

| Outcome | Meaning |
|---|---|
| `admitted` | Every item was Accepted and verified. |
| `partial` | Only Accepted, verified items are admitted. Rejected and Indeterminate items are listed with VCCC's reason. |
| `already-admitted` | The identical delivery was admitted before. The ledger is unchanged, and the verified items are returned for reading. |
| `rejected` | A check failed. The error is one of `unsafe-delivery`, `missing-report`, `bad-packet`, `bad-report`, `unknown-request`, `manifest-mismatch`, `correlation-mismatch`, `approval-missing`, `item-set-mismatch`, `wrong-source`, `pinned-digest-mismatch`, `missing-item-packet`, `unexpected-packet`, `packet-mismatch`, `too-large`, `replay` or `read-failed`. |
| `cancelled` | Intake was cancelled. |
| `timed-out` | The intake deadline passed. |

Payload SHA-256 is integrity metadata, not authentication. The trust anchors are:

- the manifest digest Nanshe issued;
- the VCCC operator's approval of that digest;
- the local delivery folder the operator names.

## Validation

| Status | Coverage |
|---|---|
| VERIFIED (Linux) | 21 `nanshe.consignment.*` cases (including the persistent ledger across sessions, and a visible ledger edit, which fails closed; deletion or rollback of the ledger is not detectable and is not claimed), also run under ASan/UBSan. One case checks VCCC's canonical digest for its own fixture manifest, and one parses a real VCCC report. A full request-to-staged-answer flow runs against a fake VCCC producer. The negative cases are forged/unknown approval, manifest tampering, stale pinned digest, duplicate delivery and replay, wrong source/MIME/correlation/item set, truncated, oversized, altered or resealed packets, unexpected and missing packets, retry, timeout, cancellation, scanner unsupported, partial consignment, unsafe folders (links, extra files, subfolders) and injected text. |
| VERIFIED (cross-repository, optional) | `nanshe.consignment.real_vccc_interop`, with `-DNANSHE_VCCC_CONSIGN=... -DNANSHE_VCCC_FIXTURES=...`. Nanshe issues a request; VCCC's real `vccc_consign` computes the same digest and delivers; Nanshe imports it as `partial` (the instruction-like item is held), and a re-import gives `already-admitted`. Persistent-ledger sessions are checked too: session A admits and records; a new session B sees `already-admitted` and reloads the items. |
| VERIFIED (cross-repository, optional) | VCCC's own loop `tests/linux_nanshe_exchange_interop.sh` (VCCC dev@3c73867, built read-only) against this `nanshe-research`: GREEN, 9 of 9, including VCCC confirming both receipts. A live run in which VCCC wrote an acknowledgement that Nanshe then read: `unknown-request` in a fresh session, `bound` with a matching report digest after import. |
| VERIFIED (Linux) | 9 `nanshe.operator_session.*` cases, including a real captured VCCC exchange (`tests/fixtures/vccc/exchange_dev_3c73867`: receipts byte-identical to those of test@869e6d7, acknowledgement bound before and after import, unknown in a fresh session), acknowledgement forgeries (renamed, flipped byte, non-canonical, wrong correlation, wrong report digest, wrong packet kind, outside the root) and a strict parser case. The other six: staged reading over local files with one recorded exchange; only operator commands are consumed (`/file`, `/web`, `/save` pass through); fail-closed refusals; manifest-only issue into a private folder followed by a fake VCCC import and staged reading of the items; persistent-ledger mode; Ctrl+C during a staged task. |
| NOT RUN | Windows/MSVC build of the chat-tools adapter, real-model answer quality, any live network |
