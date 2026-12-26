// Consignment intake: delivery folder source, binding/integrity verification, idempotent
// ledger update, NANSHE-RCA 1 acknowledgement and the BICP bridge.
#include <consignment/Consignment.h>
#include <core/Utf8Path.h>
#include <datapacket/DataPacket.h>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

namespace nanshe::consignment {

namespace fs = std::filesystem;
using salix::datapacket::Packet;
using salix::datapacket::PacketKind;

const char* outcome_name(IntakeOutcome o) noexcept {
    switch (o) {
    case IntakeOutcome::Admitted: return "admitted";
    case IntakeOutcome::Partial: return "partial";
    case IntakeOutcome::AlreadyAdmitted: return "already-admitted";
    case IntakeOutcome::Rejected: return "rejected";
    case IntakeOutcome::Cancelled: return "cancelled";
    case IntakeOutcome::TimedOut: return "timed-out";
    }
    return "unknown";
}
const char* intake_error_name(IntakeError e) noexcept {
    switch (e) {
    case IntakeError::None: return "none";
    case IntakeError::UnsafeDelivery: return "unsafe-delivery";
    case IntakeError::MissingReport: return "missing-report";
    case IntakeError::BadPacket: return "bad-packet";
    case IntakeError::BadReport: return "bad-report";
    case IntakeError::UnknownRequest: return "unknown-request";
    case IntakeError::ManifestMismatch: return "manifest-mismatch";
    case IntakeError::CorrelationMismatch: return "correlation-mismatch";
    case IntakeError::ApprovalMissing: return "approval-missing";
    case IntakeError::ItemSetMismatch: return "item-set-mismatch";
    case IntakeError::WrongSource: return "wrong-source";
    case IntakeError::PinnedDigestMismatch: return "pinned-digest-mismatch";
    case IntakeError::MissingItemPacket: return "missing-item-packet";
    case IntakeError::UnexpectedPacket: return "unexpected-packet";
    case IntakeError::PacketMismatch: return "packet-mismatch";
    case IntakeError::TooLarge: return "too-large";
    case IntakeError::Replay: return "replay";
    case IntakeError::ReadFailed: return "read-failed";
    case IntakeError::Cancelled: return "cancelled";
    case IntakeError::Timeout: return "timeout";
    }
    return "unknown";
}

bool valid_delivery_name(std::string_view name, std::uint64_t* item_id) noexcept {
    if (name == "report.sdp1") { if (item_id) *item_id = 0; return true; }
    if (name.size() < 11 || name.compare(0, 5, "item-") != 0 || name.compare(name.size() - 5, 5, ".sdp1") != 0) return false;
    const std::string_view digits = name.substr(5, name.size() - 10);
    if (digits.empty() || digits.size() > 19 || digits[0] == '0') return false;
    std::uint64_t v = 0;
    for (const char c : digits) {
        if (c < '0' || c > '9') return false;
        const std::uint64_t d = static_cast<std::uint64_t>(c - '0');
        if (v > (kMaxId - d) / 10) return false;
        v = v * 10 + d;
    }
    if (item_id) *item_id = v;
    return v != 0;
}

// ---- Folder source ---------------------------------------------------------------------
FolderConsignmentSource::FolderConsignmentSource(std::string folder, std::string label)
    : folder_(std::move(folder)), label_(std::move(label)) {}

bool FolderConsignmentSource::list(std::vector<std::string>& names, std::string& error) {
    names.clear();
    std::error_code ec;
    const fs::path dir(folder_);
    const auto st = fs::symlink_status(dir, ec);
    if (ec || !fs::is_directory(st) || fs::is_symlink(st)) { error = "delivery is not a real folder"; return false; }
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const auto s = it->symlink_status(ec);
        if (ec) break;
        const std::string name = it->path().filename().string();
        if (fs::is_symlink(s)) { error = "delivery contains a symbolic link: " + name; return false; }
        if (!fs::is_regular_file(s)) { error = "delivery contains something other than a regular file: " + name; return false; }
        if (!valid_delivery_name(name, nullptr)) { error = "delivery contains an unexpected file: " + name; return false; }
        names.push_back(name);
        if (names.size() > kMaxItems + 1) { error = "delivery has more than 17 files"; return false; }
    }
    if (ec) { error = "delivery folder could not be listed"; return false; }
    return true;
}

ReadStatus FolderConsignmentSource::read(const std::string& name, std::uint64_t max_bytes,
                                         std::vector<std::uint8_t>& bytes, std::string& error) {
    bytes.clear();
    if (!valid_delivery_name(name, nullptr)) { error = "unexpected file name"; return ReadStatus::Refused; }
    const fs::path p = nanshe::core::utf8_path(folder_) / name;
    std::error_code ec;
    const auto st = fs::symlink_status(p, ec);
    if (ec || !fs::exists(st)) { error = "missing"; return ReadStatus::Missing; }
    if (fs::is_symlink(st) || !fs::is_regular_file(st)) { error = "not a regular file"; return ReadStatus::Refused; }
    const auto size = fs::file_size(p, ec);
    if (ec) { error = "size unavailable"; return ReadStatus::Transient; }
    if (size > max_bytes) { error = "larger than allowed"; return ReadStatus::TooLarge; }
    std::ifstream f(p, std::ios::binary);
    if (!f) { error = "cannot open"; return ReadStatus::Transient; }
    bytes.resize(static_cast<std::size_t>(max_bytes + 1));
    f.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(max_bytes + 1));
    if (f.bad()) { bytes.clear(); error = "read error"; return ReadStatus::Transient; }
    bytes.resize(static_cast<std::size_t>(f.gcount()));
    if (bytes.size() > max_bytes) { bytes.clear(); error = "grew past the allowed size"; return ReadStatus::TooLarge; }
    return ReadStatus::Ok;
}

// ---- Intake ------------------------------------------------------------------------
namespace {
constexpr std::uint64_t kPacketOverhead = salix::datapacket::PacketHeaderBytes + salix::datapacket::MaxMimeLength;

struct Run {
    IConsignmentSource& source;
    RequestLedger& ledger;
    const core::IMonoClock& clock;
    const std::atomic<bool>& cancel;
    const IntakeLimits& limits;
    IntakeResult r;
    std::uint64_t t0 = 0, total = 0;

    IntakeResult fail(IntakeError e, std::string detail) {
        r.outcome = e == IntakeError::Cancelled ? IntakeOutcome::Cancelled
                  : e == IntakeError::Timeout ? IntakeOutcome::TimedOut : IntakeOutcome::Rejected;
        r.error = e;
        r.detail = std::move(detail);
        r.admitted.clear();
        r.receipt = make_receipt(r);
        return std::move(r);
    }
    // Bounded read with retry for transient failures only. Returns None or the failure.
    IntakeError fetch(const std::string& name, std::uint64_t max, std::vector<std::uint8_t>& out, std::string& why) {
        for (std::uint32_t attempt = 0; attempt < std::max<std::uint32_t>(1, limits.max_attempts); ++attempt) {
            if (cancel.load()) { why = "cancelled"; return IntakeError::Cancelled; }
            if (clock.now_ms() - t0 > limits.deadline_ms) { why = "intake deadline passed"; return IntakeError::Timeout; }
            if (attempt > 0) ++r.retries;
            const ReadStatus s = source.read(name, max, out, why);
            if (s == ReadStatus::Ok) {
                total += out.size();
                if (total > limits.max_total_bytes) { why = "delivery larger than the intake limit"; return IntakeError::TooLarge; }
                return IntakeError::None;
            }
            if (s == ReadStatus::Cancelled) return IntakeError::Cancelled;
            if (s == ReadStatus::TooLarge) { why = name + " is larger than allowed"; return IntakeError::TooLarge; }
            if (s == ReadStatus::Missing) { why = name + " is missing"; return IntakeError::MissingItemPacket; }
            if (s == ReadStatus::Refused) { why = name + ": " + why; return IntakeError::UnsafeDelivery; }
        }
        why = name + ": still failing after " + std::to_string(limits.max_attempts) + " attempts (" + why + ")";
        return IntakeError::ReadFailed;
    }
};
} // namespace

IntakeResult intake(IConsignmentSource& source, RequestLedger& ledger, const core::IMonoClock& clock,
                    const std::atomic<bool>& cancel, const IntakeLimits& limits) {
    Run run{source, ledger, clock, cancel, limits, {}, clock.now_ms(), 0};
    IntakeResult& r = run.r;
    try {
        if (cancel.load()) return run.fail(IntakeError::Cancelled, "cancelled before reading");
        std::vector<std::string> names;
        std::string why;
        if (!source.list(names, why)) return run.fail(IntakeError::UnsafeDelivery, why);
        std::set<std::string> present(names.begin(), names.end());
        if (!present.count("report.sdp1")) return run.fail(IntakeError::MissingReport, "the delivery has no report.sdp1");

        // Report packet first: it names the manifest, the correlation and the per-item ledger.
        std::vector<std::uint8_t> report_wire;
        if (const auto e = run.fetch("report.sdp1", kPacketOverhead + 256 * 1024, report_wire, why); e != IntakeError::None)
            return run.fail(e == IntakeError::MissingItemPacket ? IntakeError::MissingReport : e, why);
        r.report_packet_sha256 = salix::datapacket::sha256(report_wire);
        Packet rp;
        if (!salix::datapacket::decode_packet(report_wire, rp)) return run.fail(IntakeError::BadPacket, "report.sdp1 is not a valid SDP1 packet");
        if (rp.kind != PacketKind::ConsignmentReport || rp.mime != "text/plain")
            return run.fail(IntakeError::BadPacket, "report.sdp1 is not a text/plain report packet");
        const std::string report_text(rp.payload.begin(), rp.payload.end());
        if (!parse_report(report_text, r.report, why)) return run.fail(IntakeError::BadReport, why);
        const Report& rep = r.report;
        r.manifest_sha256 = rep.manifest_sha256;
        r.manifest_id = rep.manifest_id;
        r.correlation = rep.correlation;

        // Binding to a request THIS Nanshe issued.
        const ResearchRequest* req = ledger.find(rep.manifest_sha256);
        if (!req) return run.fail(IntakeError::UnknownRequest, "the report names a manifest this Nanshe did not issue");
        if (rep.manifest_id != req->manifest_id) return run.fail(IntakeError::ManifestMismatch, "report manifest id differs from the issued request");
        if (rep.correlation != req->correlation || rp.correlation_id != req->correlation)
            return run.fail(IntakeError::CorrelationMismatch, "correlation differs from the issued request");
        if (rep.approver.empty() || rep.approver.size() > 64) return run.fail(IntakeError::ApprovalMissing, "the report names no approver");
        if (rep.items.size() != req->items.size()) return run.fail(IntakeError::ItemSetMismatch, "the report does not list exactly the requested items");
        std::map<std::uint64_t, std::size_t> index;
        for (std::size_t i = 0; i < req->items.size(); ++i) {
            const RequestItem& q = req->items[i];
            const ReportItem& it = rep.items[i];
            if (it.id != q.id) return run.fail(IntakeError::ItemSetMismatch, "item " + std::to_string(it.id) + " is not requested item " + std::to_string(q.id));
            if (it.source != q.source_key() || it.mime != q.mime)
                return run.fail(IntakeError::WrongSource, "item " + std::to_string(it.id) + " reports a different source or MIME type than requested");
            if (it.state == "Accepted") {
                if (it.size > q.max_bytes) return run.fail(IntakeError::TooLarge, "item " + std::to_string(it.id) + " exceeds its requested size");
                if (q.pinned && *q.pinned != it.sha256)
                    return run.fail(IntakeError::PinnedDigestMismatch, "item " + std::to_string(it.id) + " was accepted with a digest other than the pinned one");
                index[it.id] = i;
            }
        }
        // Exactly one packet per accepted item, nothing else.
        for (const auto& n : names) {
            std::uint64_t id = 0;
            valid_delivery_name(n, &id);
            if (id != 0 && !index.count(id)) return run.fail(IntakeError::UnexpectedPacket, n + " is not an accepted item of this consignment");
        }
        std::string fp = "NANSHE-CONSIGNMENT-FP-1";
        const auto rd = salix::datapacket::sha256(report_wire);
        fp.append(reinterpret_cast<const char*>(rd.data()), rd.size());
        for (std::size_t i = 0; i < req->items.size(); ++i) {
            const RequestItem& q = req->items[i];
            const ReportItem& it = rep.items[i];
            if (it.state != "Accepted") {
                r.not_admitted.push_back({it.id, it.state, it.reason, it.source, it.detail});
                continue;
            }
            const std::string name = "item-" + std::to_string(it.id) + ".sdp1";
            if (!present.count(name)) return run.fail(IntakeError::MissingItemPacket, name + " is missing for an accepted item");
            std::vector<std::uint8_t> wire;
            if (const auto e = run.fetch(name, kPacketOverhead + q.max_bytes, wire, why); e != IntakeError::None) return run.fail(e, why);
            Packet p;
            if (!salix::datapacket::decode_packet(wire, p)) return run.fail(IntakeError::BadPacket, name + " is not a valid SDP1 packet (truncated or altered)");
            const PacketKind want = text_mime(q.mime) ? PacketKind::PassiveText : PacketKind::PassiveBinary;
            if (p.kind != want || p.correlation_id != req->correlation || p.mime != q.mime || p.payload.size() != it.size ||
                salix::datapacket::sha256(p.payload) != it.sha256)
                return run.fail(IntakeError::PacketMismatch, name + " does not match the report's ledger entry");
            AdmittedItem a;
            a.id = it.id;
            a.mime = it.mime;
            a.source = it.source;
            a.provenance = it.provenance;
            a.detail = it.detail;
            a.sha256 = it.sha256;
            a.payload = std::move(p.payload);
            const auto wd = salix::datapacket::sha256(wire);
            fp += std::to_string(it.id);
            fp.append(reinterpret_cast<const char*>(wd.data()), wd.size());
            r.admitted.push_back(std::move(a));
        }
        r.fingerprint = salix::datapacket::sha256(reinterpret_cast<const std::uint8_t*>(fp.data()), fp.size());

        // Idempotency and replay: one admission per issued request.
        if (const auto st = ledger.state(rep.manifest_sha256); st && *st == RequestState::Admitted) {
            if (ledger.admitted_fingerprint(rep.manifest_sha256) == r.fingerprint) {
                r.outcome = IntakeOutcome::AlreadyAdmitted;
                r.detail = "this exact delivery was already admitted; nothing new was admitted (verified items available for reading)";
                r.receipt = make_receipt(r);
                return std::move(r);
            }
            return run.fail(IntakeError::Replay, "a different delivery was already admitted for this request");
        }
        if (cancel.load()) return run.fail(IntakeError::Cancelled, "cancelled before admission");
        ledger.mark_admitted(rep.manifest_sha256, r.fingerprint);
        r.outcome = r.not_admitted.empty() ? IntakeOutcome::Admitted : IntakeOutcome::Partial;
        r.detail = std::to_string(r.admitted.size()) + " of " + std::to_string(req->items.size()) + " item(s) accepted by VCCC and verified" +
                   (r.admitted.empty() ? "; nothing to read" : "");
        r.receipt = make_receipt(r);
        return std::move(r);
    } catch (...) {
        return run.fail(IntakeError::ReadFailed, "unexpected failure while reading the delivery");
    }
}

// ---- Persistent ledger ------------------------------------------------------------------
std::string manifest_file_name(const ResearchRequest& r) {
    return "request-" + std::to_string(r.manifest_id) + "-" + std::to_string(r.correlation) + ".rcm";
}

namespace {
bool valid_manifest_file_name(const std::string& n) {
    if (n.size() < 13 || n.compare(0, 8, "request-") != 0 || n.compare(n.size() - 4, 4, ".rcm") != 0) return false;
    const std::string mid = n.substr(8, n.size() - 12);
    const auto dash = mid.find('-');
    if (dash == std::string::npos || dash == 0 || dash + 1 == mid.size()) return false;
    for (std::size_t i = 0; i < mid.size(); ++i)
        if (i != dash && (mid[i] < '0' || mid[i] > '9')) return false;
    return mid[0] != '0' && mid[dash + 1] != '0';
}
bool regular_file(const fs::path& p) {
    std::error_code ec;
    const auto st = fs::symlink_status(p, ec);
    return !ec && fs::is_regular_file(st) && !fs::is_symlink(st);
}
bool append_line(const std::string& dir, const std::string& line, std::string& error) {
    const fs::path p = nanshe::core::utf8_path(dir) / kLedgerFileName;
    std::error_code ec;
    const bool fresh = !fs::exists(fs::symlink_status(p, ec));
    if (!fresh && !regular_file(p)) { error = "ledger file is not a regular file"; return false; }
    std::ofstream f(p, std::ios::binary | std::ios::app);
    if (!f) { error = "cannot open the request ledger for appending"; return false; }
    if (fresh) f << "NANSHE-RCL 1\n";
    f << line << '\n';
    f.flush();
    if (!f) { error = "cannot write the request ledger"; return false; }
    return true;
}
std::string slurp(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}
} // namespace

bool load_ledger(const std::string& dir, RequestLedger& ledger, std::string& error) {
    const fs::path p = nanshe::core::utf8_path(dir) / kLedgerFileName;
    std::error_code ec;
    if (!fs::exists(fs::symlink_status(p, ec))) return true;            // no ledger yet
    if (!regular_file(p)) { error = "ledger file is not a regular file"; return false; }
    const auto size = fs::file_size(p, ec);
    if (ec || size > 4 * 1024 * 1024) { error = "ledger file is unreadable or too large"; return false; }
    const std::string text = slurp(p);
    if (text.empty() || text.back() != '\n') { error = "ledger file is truncated"; return false; }
    RequestLedger loaded;
    std::size_t at = 0, number = 0;
    while (at < text.size()) {
        const std::size_t end = text.find('\n', at);
        const std::string line = text.substr(at, end - at);
        at = end + 1;
        ++number;
        const std::string where = "ledger line " + std::to_string(number) + ": ";
        if (number == 1) {
            if (line != "NANSHE-RCL 1") { error = where + "expected \"NANSHE-RCL 1\""; return false; }
            continue;
        }
        std::istringstream in(line);
        std::string kind, hex, third, extra;
        in >> kind >> hex >> third;
        Digest d{};
        if ((in >> extra) || !from_hex(hex, d) || third.empty()) { error = where + "malformed"; return false; }
        if (kind == "issued") {
            if (!valid_manifest_file_name(third)) { error = where + "bad manifest file name"; return false; }
            const fs::path m = nanshe::core::utf8_path(dir) / third;
            if (!regular_file(m) || fs::file_size(m, ec) > kMaxManifestTextBytes) { error = where + "manifest file missing or not a regular file"; return false; }
            ResearchRequest r;
            std::string why;
            if (!parse_manifest(slurp(m), r, why)) { error = where + "manifest refused: " + why; return false; }
            if (manifest_digest(r) != d || manifest_file_name(r) != third) { error = where + "manifest file does not match its recorded digest"; return false; }
            if (!loaded.issue(r, why)) { error = where + why; return false; }
        } else if (kind == "admitted") {
            Digest fp{};
            if (!from_hex(third, fp) || loaded.state(d) != RequestState::Issued) { error = where + "admission without a matching issued request"; return false; }
            loaded.mark_admitted(d, fp);
        } else {
            error = where + "unknown record";
            return false;
        }
    }
    for (const auto& d : loaded.digests()) {
        if (ledger.find(d)) continue;
        std::string why;
        if (!ledger.issue(*loaded.find(d), why)) { error = "ledger conflicts with this session: " + why; return false; }
        if (const auto fp = loaded.admitted_fingerprint(d)) ledger.mark_admitted(d, *fp);
    }
    return true;
}

bool record_issue(const std::string& dir, const ResearchRequest& r, std::string& error) {
    if (!validate_request(r, error)) return false;
    const fs::path m = nanshe::core::utf8_path(dir) / manifest_file_name(r);
    const std::string text = canonical_manifest(r);
    std::error_code ec;
    if (fs::exists(fs::symlink_status(m, ec))) {
        if (!regular_file(m) || slurp(m) != text) { error = "a different manifest file with this name already exists"; return false; }
    } else {
        std::ofstream f(m, std::ios::binary);
        f << text;
        f.flush();
        if (!f) { error = "cannot write the manifest file"; return false; }
    }
    return append_line(dir, "issued " + to_hex(manifest_digest(r)) + " " + manifest_file_name(r), error);
}

bool record_admission(const std::string& dir, const Digest& manifest, const Digest& fingerprint, std::string& error) {
    return append_line(dir, "admitted " + to_hex(manifest) + " " + to_hex(fingerprint), error);
}

std::string make_receipt(const IntakeResult& r) {
    std::ostringstream s;
    s << "NANSHE-RCA 1\nmanifest " << r.manifest_id << "\ncorrelation " << r.correlation << "\nmanifest-sha256 "
      << (r.manifest_id ? to_hex(r.manifest_sha256) : std::string("-")) << "\noutcome " << outcome_name(r.outcome) << "\nerror "
      << intake_error_name(r.error) << "\nfingerprint "
      << ((r.outcome == IntakeOutcome::Admitted || r.outcome == IntakeOutcome::Partial || r.outcome == IntakeOutcome::AlreadyAdmitted)
              ? to_hex(r.fingerprint) : std::string("-"))
      << "\n";
    // An already-admitted receipt admits nothing new, so it lists no "admitted" lines (the
    // receipt contract VCCC's consumer checks since dev@3c73867), even though the result still
    // carries the verified items so this session can read them again.
    if (r.outcome != IntakeOutcome::AlreadyAdmitted)
        for (const auto& a : r.admitted) s << "item " << a.id << " admitted sha256=" << to_hex(a.sha256) << "\n";
    for (const auto& n : r.not_admitted) s << "item " << n.id << " not-admitted " << n.state << ' ' << n.reason << "\n";
    s << "end\n";
    return s.str();
}

std::string item_origin(const IntakeResult& r, const AdmittedItem& item) {
    return "VCCC consignment " + std::to_string(r.manifest_id) + "/" + std::to_string(r.correlation) + " item " + std::to_string(item.id) +
           " " + item.source + " sha256 " + to_hex(item.sha256).substr(0, 16) + "... approved by " + r.report.approver +
           "; inspector: " + r.report.inspector;
}

std::vector<std::string> admit_to_sources(const IntakeResult& r, bicp::SourceSet& sources) {
    std::vector<std::string> notes;
    for (const auto& a : r.admitted) {
        if (!text_mime(a.mime)) { notes.push_back("item " + std::to_string(a.id) + " (" + a.mime + ") is binary: not readable by staged text reading"); continue; }
        const std::string ref = a.source.substr(a.source.find(':') + 1);
        bicp::Modality m = a.mime == "text/markdown" ? bicp::Modality::Markdown : bicp::Modality::PlainText;
        if (a.mime == "text/plain" && bicp::modality_from_name(ref) == bicp::Modality::CxxText) m = bicp::Modality::CxxText;
        const auto e = sources.admit(m, ref, item_origin(r, a), std::string(a.payload.begin(), a.payload.end()));
        if (e != bicp::Error::None) notes.push_back("item " + std::to_string(a.id) + " refused by staged-reading admission: " + bicp::error_name(e));
    }
    return notes;
}

} // namespace nanshe::consignment
