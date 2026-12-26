#ifndef SALIX_NANSHE_CONSIGNMENT_H
#define SALIX_NANSHE_CONSIGNMENT_H
// Nanshe side of the offline research-consignment exchange with VCCC.
//
//   Nanshe (requester)                      VCCC (owner of approval, retrieval, inspection)
//   ResearchRequest --canonical VCCC-RCM 1--> operator approves the exact manifest SHA-256
//                                             retrieve -> quarantine -> inspect -> ledger
//   intake() <--- consignment-<m>-<c>/ { item-<id>.sdp1 ..., report.sdp1 (VCCC-RCR 1) }
//   -> checked AdmittedItems -> BICP passive snapshots (/staged, /show, follow-up)
//
// The wire forms are VCCC's PUBLISHED formats (VCCC dev@6ed2d30 research_consignment:
// manifest.cpp, coordinator.cpp report(), datapacket.hpp) and Nanshe's own SDP1 codec.
// Nothing here fetches, executes, approves or writes: Nanshe never approves its own
// request, never follows model-proposed instructions, and only READS an operator-named
// delivery folder. Payload SHA-256 is integrity metadata, not source authentication: the
// binding is the manifest digest Nanshe issued, the correlation and VCCC's ledger.
// No new transport: NSH1 v1 is unchanged and does not carry consignments.
#include <bicp/Bicp.h>
#include <core/GenerationTurn.h>
#include <datapacket/Sha256.h>
#include <atomic>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace nanshe::consignment {

using Digest = salix::datapacket::Digest;
std::string to_hex(const Digest& d);
bool from_hex(std::string_view hex, Digest& out) noexcept;

// ---- VCCC-RCM 1 research request (mirrors VCCC's published limits exactly) ----------------
inline constexpr std::size_t kMaxManifestTextBytes = 64 * 1024;
inline constexpr std::size_t kMaxItems = 16;
inline constexpr std::uint32_t kMaxItemBytes = 1024u * 1024u;
inline constexpr std::uint64_t kMaxDeclaredTotalBytes = 8ull * 1024u * 1024u;
inline constexpr std::size_t kMaxLocalPathBytes = 255;
inline constexpr std::size_t kMaxPathComponents = 16;
inline constexpr std::size_t kMaxPurposeBytes = 200;
inline constexpr std::uint64_t kMaxId = 0x7fffffffffffffffull;

struct RequestItem {
    std::uint64_t id = 0;
    std::uint32_t max_bytes = 0;
    std::string mime;
    bool https = false;                 // https items are requests only: VCCC M01 never fetches them
    std::string reference;              // local: relative path under VCCC's approved source folder
    std::optional<Digest> pinned;       // local only
    std::string source_key() const { return (https ? "https:" : "local:") + reference; }
};
struct ResearchRequest {
    std::uint64_t manifest_id = 0;
    std::uint64_t correlation = 0;
    std::string purpose;                // printable ASCII; untrusted display text for VCCC
    std::vector<RequestItem> items;
};
bool allowed_mime(std::string_view mime) noexcept;
bool text_mime(std::string_view mime) noexcept;
bool validate_request(const ResearchRequest& r, std::string& error);
std::string canonical_manifest(const ResearchRequest& r);     // exact VCCC-RCM 1 text
Digest manifest_digest(const ResearchRequest& r);             // what VCCC's approval must name
// Strict: the text must be valid VCCC-RCM 1 AND byte-identical to its canonical form, so a
// tampered or re-ordered file is refused instead of silently normalised.
bool parse_manifest(const std::string& text, ResearchRequest& out, std::string& error);

// Untrusted proposals (for example from a model answer). Lines of the form
//   NEED local <relative/path> <mime>     or     NEED https <reference> <mime>
// become PROPOSALS only; they join a request solely by an explicit operator command.
// Every other line, including instructions, is ignored.
struct Proposal {
    bool https = false;
    std::string reference, mime;
};
std::vector<Proposal> parse_need_proposals(std::string_view untrusted_text, std::size_t max = 16);

// ---- VCCC-RCR 1 consignment report (VCCC's published report grammar) -------------------
struct ReportItem {
    std::uint64_t id = 0;
    std::string state;                  // Accepted | Rejected | Indeterminate
    std::string reason;                 // VCCC's stable reason name
    std::uint64_t size = 0;
    bool hashed = false;
    Digest sha256{};
    std::string mime, source, detail, provenance;
};
struct Report {
    std::uint64_t manifest_id = 0, correlation = 0;
    Digest manifest_sha256{};
    std::string approver, purpose, inspector, source_adapter;
    std::uint64_t started_ms = 0, finished_ms = 0;
    std::uint64_t accepted = 0, rejected = 0, indeterminate = 0;
    std::vector<ReportItem> items;
};
bool parse_report(const std::string& text, Report& out, std::string& error);

// ---- Request ledger: what this Nanshe issued, and what it already admitted --------------
enum class RequestState : std::uint8_t { Issued, Admitted, Refused };
class RequestLedger {
public:
    // Records a validated request. Refuses invalid requests and any reuse of a correlation
    // or manifest digest already in the ledger.
    bool issue(const ResearchRequest& r, std::string& error);
    const ResearchRequest* find(const Digest& manifest) const;
    std::optional<RequestState> state(const Digest& manifest) const;
    std::optional<Digest> admitted_fingerprint(const Digest& manifest) const;
    void mark_admitted(const Digest& manifest, const Digest& fingerprint);
    void mark_refused(const Digest& manifest);
    std::size_t size() const noexcept { return entries_.size(); }
    std::vector<Digest> digests() const;
private:
    struct Entry { ResearchRequest request; RequestState state = RequestState::Issued; Digest fingerprint{}; };
    std::map<Digest, Entry> entries_;
};

// ---- Persistent ledger (N1 option B: developer-implemented; owner option selection not
// established; final owner acceptance pending) ---------------------------------------------
// Append-only "NANSHE-RCL 1" text file in the operator's evidence folder, beside the issued
// manifests (request-<id>-<correlation>.rcm). Lines: "issued <manifest-sha256> <manifest file>"
// and "admitted <manifest-sha256> <fingerprint>". Loading fails closed on any inconsistency it
// can see. Cross-session replay detection is CONDITIONAL on this local ledger staying intact
// and trustworthy: it is not signed, not tamper-proof and not rollback-resistant. Anyone who
// can write the evidence folder can delete or roll it back, and a deleted ledger is
// indistinguishable from first use. Without an evidence folder the ledger is RAM-only.
inline constexpr const char* kLedgerFileName = "nanshe-requests.rcl";
std::string manifest_file_name(const ResearchRequest& r);
bool load_ledger(const std::string& dir, RequestLedger& ledger, std::string& error);
bool record_issue(const std::string& dir, const ResearchRequest& r, std::string& error);
bool record_admission(const std::string& dir, const Digest& manifest, const Digest& fingerprint, std::string& error);

// ---- Delivery source (the transport seam) ---------------------------------------------
enum class ReadStatus : std::uint8_t { Ok, Transient, Refused, TooLarge, Missing, Cancelled };
class IConsignmentSource {
public:
    virtual ~IConsignmentSource() = default;
    virtual std::string describe() const = 0;                // never a private absolute path
    // Names of the delivered files; false with an error when the delivery itself is unsafe.
    virtual bool list(std::vector<std::string>& names, std::string& error) = 0;
    virtual ReadStatus read(const std::string& name, std::uint64_t max_bytes,
                            std::vector<std::uint8_t>& bytes, std::string& error) = 0;
};
// A delivered consignment folder named by the operator, read-only. The folder and every
// entry must be real (no symbolic links), entries must be regular files named
// item-<id>.sdp1 or report.sdp1, and nothing else may be present.
class FolderConsignmentSource final : public IConsignmentSource {
public:
    explicit FolderConsignmentSource(std::string folder, std::string label);
    std::string describe() const override { return label_; }
    bool list(std::vector<std::string>& names, std::string& error) override;
    ReadStatus read(const std::string& name, std::uint64_t max_bytes,
                    std::vector<std::uint8_t>& bytes, std::string& error) override;
private:
    std::string folder_, label_;
};
bool valid_delivery_name(std::string_view name, std::uint64_t* item_id) noexcept;   // 0 = report

// ---- Intake ------------------------------------------------------------------------
enum class IntakeOutcome : std::uint8_t { Admitted, Partial, AlreadyAdmitted, Rejected, Cancelled, TimedOut };
const char* outcome_name(IntakeOutcome o) noexcept;
enum class IntakeError : std::uint8_t {
    None, UnsafeDelivery, MissingReport, BadPacket, BadReport, UnknownRequest, ManifestMismatch,
    CorrelationMismatch, ApprovalMissing, ItemSetMismatch, WrongSource, PinnedDigestMismatch,
    MissingItemPacket, UnexpectedPacket, PacketMismatch, TooLarge, Replay, ReadFailed, Cancelled, Timeout
};
const char* intake_error_name(IntakeError e) noexcept;

struct IntakeLimits {
    std::uint32_t max_attempts = 3;                  // per file, for Transient reads only
    std::uint64_t deadline_ms = 30000;               // whole intake
    std::uint64_t max_total_bytes = kMaxDeclaredTotalBytes + 17 * 256 + 64 * 1024;
};
struct AdmittedItem {
    std::uint64_t id = 0;
    std::string mime, source, provenance, detail;
    Digest sha256{};
    std::vector<std::uint8_t> payload;               // exact bytes, digest-verified twice
};
struct NotAdmittedItem {
    std::uint64_t id = 0;
    std::string state, reason, source, detail;
};
struct IntakeResult {
    IntakeOutcome outcome = IntakeOutcome::Rejected;
    IntakeError error = IntakeError::None;
    std::string detail;                              // plain text, no private paths
    Digest manifest_sha256{};
    std::uint64_t manifest_id = 0, correlation = 0;
    Digest fingerprint{};                            // over the report and every delivered packet
    Report report;
    std::vector<AdmittedItem> admitted;
    std::vector<NotAdmittedItem> not_admitted;
    std::uint32_t retries = 0;
    std::string receipt;                             // NANSHE-RCA 1 acknowledgement text
    Digest report_packet_sha256{};                   // SHA-256 of the report.sdp1 bytes read (zero if none)
};
// Verifies one delivery against the request this Nanshe issued, then records the result in
// the ledger. Admitted: every item Accepted and verified. Partial: some items Rejected or
// Indeterminate (only Accepted, verified items are admitted). AlreadyAdmitted: the identical
// delivery was admitted before (idempotent: the ledger is unchanged; the same verified items
// are returned so a later session can read them again). Rejected: any binding
// or integrity failure; nothing from the delivery is admitted. Never throws.
IntakeResult intake(IConsignmentSource& source, RequestLedger& ledger, const core::IMonoClock& clock,
                    const std::atomic<bool>& cancel, const IntakeLimits& limits = {});
std::string make_receipt(const IntakeResult& r);

// ---- VCCC acknowledgement reader ("VCCC-RCA 1", VCCC dev@3c73867) ----------------------
// VCCC writes outbox/ack-<manifest>-<correlation>.sdp1 (SDP1 kind ConsignmentReport, MIME
// text/vnd.vccc.rca) once per request. Nanshe reads it as VCCC's STATUS statement only: an
// acknowledgement admits nothing, changes no ledger state and is not authentication. Items
// are admitted only by intake() of the delivery folder itself.
inline constexpr const char* kAckMime = "text/vnd.vccc.rca";
inline constexpr std::size_t kMaxAckTextBytes = 8192;
struct Ack {
    std::uint64_t manifest_id = 0, correlation = 0;
    std::string outcome;                             // delivered | refused | cancelled | delivery-failed
    std::string request_sha256, manifest_sha256;     // lowercase hex
    std::string approver, delivery, report_sha256;   // delivery/report "-" unless delivered
    std::uint64_t accepted = 0, rejected = 0, indeterminate = 0;
    std::string detail;
};
// Strict: exactly VCCC's canonical text (field order, single spaces, LF, printable ASCII).
bool parse_ack(const std::string& text, Ack& out, std::string& error);
std::string canonical_ack(const Ack& a);
// Verifies SDP1 framing and content digest, kind, MIME and packet/ack correlation.
bool decode_ack_packet(const std::vector<std::uint8_t>& wire, Ack& out, std::string& error);
bool parse_ack_file_name(const std::string& name, std::uint64_t& manifest_id, std::uint64_t& correlation);
enum class AckVerdict : std::uint8_t { Bound, Unknown, Mismatch };
const char* ack_verdict_name(AckVerdict v) noexcept;
struct AckCheck {
    AckVerdict verdict = AckVerdict::Unknown;
    std::string detail;
    bool request_is_nanshe_rcm = false;              // VCCC received Nanshe's .rcm bytes unchanged
    const ResearchRequest* request = nullptr;
};
// Binds an acknowledgement to a request in the ledger: Unknown when this Nanshe did not issue
// that manifest digest; Mismatch when ids, file name, delivery folder or (when the delivery
// was imported) the report digest disagree. `imported_report` is the report.sdp1 digest of
// the matching delivery imported in this session, if any.
AckCheck check_ack(const Ack& a, const std::string& file_name, const RequestLedger& ledger,
                   const std::optional<Digest>& imported_report);

// ---- BICP bridge ----------------------------------------------------------------------
// Admits verified TEXT items as passive snapshots (markdown -> Markdown, other text ->
// PlainText). Binary items are reported, never admitted to staged text reading. BICP's own
// admission rules still apply. Returns one note per item that was not admitted.
std::vector<std::string> admit_to_sources(const IntakeResult& r, bicp::SourceSet& sources);
std::string item_origin(const IntakeResult& r, const AdmittedItem& item);

} // namespace nanshe::consignment
#endif
