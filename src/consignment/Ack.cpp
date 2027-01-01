// VCCC acknowledgement reader: see Consignment.h. Format: VCCC dev@3c73867,
// include/vccc/linux_research_exchange.hpp and src/linux_research_exchange.cpp (read only).
#include <consignment/Consignment.h>
#include <datapacket/DataPacket.h>
#include <sstream>

namespace nanshe::consignment {
namespace {
bool printable(const std::string& s) noexcept {
    for (const char c : s) {
        const auto u = static_cast<unsigned char>(c);
        if (u < 0x20 || u > 0x7e) return false;
    }
    return true;
}
bool number(const std::string& s, std::uint64_t& out) noexcept {
    if (s.empty() || s.size() > 20 || (s.size() > 1 && s[0] == '0')) return false;
    std::uint64_t v = 0;
    for (const char c : s) {
        if (c < '0' || c > '9') return false;
        const auto d = static_cast<std::uint64_t>(c - '0');
        if (v > (UINT64_MAX - d) / 10) return false;
        v = v * 10 + d;
    }
    out = v;
    return true;
}
bool hex64(const std::string& s) noexcept {
    return s.size() == 64 && s.find_first_not_of("0123456789abcdef") == std::string::npos;
}
std::string folder_name(std::uint64_t m, std::uint64_t c) {
    return "consignment-" + std::to_string(m) + "-" + std::to_string(c);
}
} // namespace

std::string canonical_ack(const Ack& a) {
    std::ostringstream o;
    o << "VCCC-RCA 1\nmanifest " << a.manifest_id << "\ncorrelation " << a.correlation << "\noutcome " << a.outcome
      << "\nrequest-sha256 " << a.request_sha256 << "\nmanifest-sha256 " << a.manifest_sha256 << "\napprover " << a.approver
      << "\ndelivery " << a.delivery << "\nreport-sha256 " << a.report_sha256 << "\nsummary accepted=" << a.accepted
      << " rejected=" << a.rejected << " indeterminate=" << a.indeterminate << "\ndetail " << a.detail << "\nend\n";
    return o.str();
}

bool parse_ack(const std::string& text, Ack& out, std::string& error) {
    error.clear();
    if (text.empty() || text.size() > kMaxAckTextBytes || text.back() != '\n') { error = "acknowledgement size or ending is wrong"; return false; }
    std::vector<std::string> lines;
    for (std::size_t at = 0; at < text.size();) {
        const std::size_t nl = text.find('\n', at);
        lines.push_back(text.substr(at, nl - at));
        at = nl + 1;
    }
    for (const auto& l : lines)
        if (!printable(l)) { error = "acknowledgement holds a control or non-ASCII character"; return false; }
    static const char* const keys[] = {"VCCC-RCA", "manifest", "correlation", "outcome", "request-sha256", "manifest-sha256",
                                       "approver", "delivery", "report-sha256", "summary", "detail"};
    if (lines.size() != 12 || lines[11] != "end") { error = "acknowledgement must have 11 fields and end"; return false; }
    std::vector<std::string> v;
    for (std::size_t i = 0; i < 11; ++i) {
        const std::string k = std::string(keys[i]) + " ";
        if (lines[i].compare(0, k.size(), k) != 0 || lines[i].size() == k.size()) { error = std::string("bad ") + keys[i] + " line"; return false; }
        v.push_back(lines[i].substr(k.size()));
    }
    Ack a;
    if (v[0] != "1") { error = "unknown acknowledgement version"; return false; }
    if (!number(v[1], a.manifest_id) || !number(v[2], a.correlation) || !a.manifest_id || !a.correlation) { error = "bad ids"; return false; }
    a.outcome = v[3];
    if (a.outcome != "delivered" && a.outcome != "refused" && a.outcome != "cancelled" && a.outcome != "delivery-failed") {
        error = "unknown outcome";
        return false;
    }
    a.request_sha256 = v[4];
    a.manifest_sha256 = v[5];
    if (!hex64(a.request_sha256) || !hex64(a.manifest_sha256)) { error = "bad request or manifest digest"; return false; }
    a.approver = v[6];
    if (a.approver.size() > 67) { error = "approver is too long"; return false; }
    a.delivery = v[7];
    a.report_sha256 = v[8];
    const bool delivered = a.outcome == "delivered";
    if (delivered != (a.delivery != "-") || delivered != hex64(a.report_sha256) || (!delivered && a.report_sha256 != "-")) {
        error = "delivery and report digest must be present exactly when delivered";
        return false;
    }
    std::istringstream s(v[9]);
    std::string t1, t2, t3, extra;
    if (!(s >> t1 >> t2 >> t3) || (s >> extra) || t1.compare(0, 9, "accepted=") != 0 || t2.compare(0, 9, "rejected=") != 0 ||
        t3.compare(0, 14, "indeterminate=") != 0 || !number(t1.substr(9), a.accepted) || !number(t2.substr(9), a.rejected) ||
        !number(t3.substr(14), a.indeterminate) || a.accepted + a.rejected + a.indeterminate > 16) {
        error = "bad summary line";
        return false;
    }
    a.detail = v[10];
    if (a.detail.size() > 403) { error = "detail is too long"; return false; }
    if (canonical_ack(a) != text) { error = "acknowledgement is not in canonical form"; return false; }
    out = std::move(a);
    return true;
}

bool decode_ack_packet(const std::vector<std::uint8_t>& wire, Ack& out, std::string& error) {
    salix::datapacket::Packet p;
    if (!salix::datapacket::decode_packet(wire, p)) { error = "not a valid SDP1 packet (framing or content digest)"; return false; }
    if (p.kind != salix::datapacket::PacketKind::ConsignmentReport || p.mime != kAckMime) { error = "not a VCCC acknowledgement packet"; return false; }
    if (!parse_ack(std::string(p.payload.begin(), p.payload.end()), out, error)) return false;
    if (out.correlation != p.correlation_id) { error = "packet correlation differs from the acknowledgement"; return false; }
    return true;
}

bool parse_ack_file_name(const std::string& name, std::uint64_t& manifest_id, std::uint64_t& correlation) {
    const std::string pre = "ack-", suf = ".sdp1";
    if (name.size() <= pre.size() + suf.size() || name.compare(0, pre.size(), pre) != 0 ||
        name.compare(name.size() - suf.size(), suf.size(), suf) != 0)
        return false;
    const std::string mid = name.substr(pre.size(), name.size() - pre.size() - suf.size());
    const auto dash = mid.find('-');
    if (dash == std::string::npos) return false;
    return number(mid.substr(0, dash), manifest_id) && number(mid.substr(dash + 1), correlation) && manifest_id && correlation;
}

const char* ack_verdict_name(AckVerdict v) noexcept {
    switch (v) {
    case AckVerdict::Bound: return "bound";
    case AckVerdict::Unknown: return "unknown-request";
    case AckVerdict::Mismatch: return "mismatch";
    }
    return "mismatch";
}

AckCheck check_ack(const Ack& a, const std::string& file_name, const RequestLedger& ledger,
                   const std::optional<Digest>& imported_report) {
    AckCheck c;
    auto mismatch = [&](std::string why) { c.verdict = AckVerdict::Mismatch; c.detail = std::move(why); return c; };
    std::uint64_t fm = 0, fc = 0;
    if (!parse_ack_file_name(file_name, fm, fc)) return mismatch("file name is not ack-<manifest>-<correlation>.sdp1");
    if (fm != a.manifest_id || fc != a.correlation) return mismatch("file name differs from the acknowledged ids");
    Digest d{};
    if (!from_hex(a.manifest_sha256, d)) return mismatch("bad manifest digest");
    c.request = ledger.find(d);
    if (!c.request) {
        c.verdict = AckVerdict::Unknown;
        c.detail = "this Nanshe did not issue manifest " + a.manifest_sha256.substr(0, 16) + "... in this ledger";
        return c;
    }
    if (c.request->manifest_id != a.manifest_id || c.request->correlation != a.correlation)
        return mismatch("ids differ from the request issued with that manifest digest");
    if (a.accepted + a.rejected + a.indeterminate > c.request->items.size())
        return mismatch("summary counts more items than the request holds");
    c.request_is_nanshe_rcm = a.request_sha256 == a.manifest_sha256;  // the .rcm file bytes are the canonical text
    if (a.outcome == "delivered") {
        if (a.delivery != folder_name(a.manifest_id, a.correlation)) return mismatch("delivery folder name differs from the request ids");
        if (imported_report && to_hex(*imported_report) != a.report_sha256)
            return mismatch("report digest differs from the delivery imported in this session");
    }
    c.verdict = AckVerdict::Bound;
    c.detail = "bound to the request this Nanshe issued";
    return c;
}

} // namespace nanshe::consignment
