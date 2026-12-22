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
/consignments | /consignment forget
--manifest FILE  --consignment FOLDER       the same, at start-up (one-shot use with --staged-ask)
```

`/request issue` records the request in the ledger. **Nanshe never approves its own request.**

**Persistent request ledger (owner decision N1, option B).** With `--evidence DIR`, issued
manifests are written as `request-<id>-<correlation>.rcm`, and an append-only
`nanshe-requests.rcl` (`NANSHE-RCL 1`) records `issued` and `admitted` lines.

At start-up the ledger is reloaded:

- every manifest is re-parsed strictly and must match its recorded digest;
- an admission must follow its own issue;
- any inconsistency stops the CLI (fail closed).

So one admission per request, and replay refusal, hold across sessions. The ledger also binds
a delivery without a manifest argument. Importing an already-admitted delivery in a later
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
| VERIFIED (Linux) | 21 `nanshe.consignment.*` cases (including the persistent ledger across sessions and ledger tampering, which fails closed), also run under ASan/UBSan. One case checks VCCC's canonical digest for its own fixture manifest, and one parses a real VCCC report. A full request-to-staged-answer flow runs against a fake VCCC producer. The negative cases are forged/unknown approval, manifest tampering, stale pinned digest, duplicate delivery and replay, wrong source/MIME/correlation/item set, truncated, oversized, altered or resealed packets, unexpected and missing packets, retry, timeout, cancellation, scanner unsupported, partial consignment, unsafe folders (links, extra files, subfolders) and injected text. |
| VERIFIED (cross-repository, optional) | `nanshe.consignment.real_vccc_interop`, with `-DNANSHE_VCCC_CONSIGN=... -DNANSHE_VCCC_FIXTURES=...`. Nanshe issues a request; VCCC's real `vccc_consign` computes the same digest and delivers; Nanshe imports it as `partial` (the instruction-like item is held), and a re-import gives `already-admitted`. Persistent-ledger sessions are checked too: session A admits and records; a new session B sees `already-admitted` and reloads the items. |
| NOT RUN | Windows/MSVC, real-model answer quality, any live network |
