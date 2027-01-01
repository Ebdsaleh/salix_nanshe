#include <research/ResearchSession.h>
#include <research/GroundedPrompt.h>
#include <research/HtmlText.h>
#include <datapacket/Manifest.h>
#include <datapacket/NetworkPolicy.h>
#include <datapacket/RedirectPolicy.h>
#include <chrono>
#include <ctime>
namespace nanshe::research {
using namespace salix::datapacket;
std::string hex_digest(const Digest& d) {
    static const char* h = "0123456789abcdef";
    std::string s;
    for (const auto b : d) { s.push_back(h[b >> 4]); s.push_back(h[b & 15]); }
    return s;
}
std::string utc_iso8601(std::uint64_t ms) {
    const std::time_t t = static_cast<std::time_t>(ms / 1000);
    std::tm tm{};
#if defined(_WIN32)
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", &tm);
    return buf;
}
namespace {
struct HeaderGuard {                     // credentials never outlive one provider request
    IReadingPort& port;
    ~HeaderGuard() { port.clear_headers(); }
};
const ConsignmentEvent* last_event(const ConsignmentReport& r, std::uint64_t id) {
    const ConsignmentEvent* e = nullptr;
    for (const auto& ev : r.events()) if (ev.item_id == id) e = &ev;
    return e;
}
const char* decision_name(Decision d) {
    switch (d) {
    case Decision::Pending: return "pending"; case Decision::Policy: return "evidence-or-policy-refused";
    case Decision::FetchError: return "fetch-failed"; case Decision::MimeMismatch: return "content-type-or-encoding-refused";
    case Decision::ScannerFailure: return "scanner-failure"; case Decision::Malware: return "malware";
    case Decision::OperatorRefused: return "operator-refused"; case Decision::Approved: return "approved";
    case Decision::Cancelled: return "cancelled"; case Decision::ReadingOnly: return "delivered-for-reading";
    }
    return "unknown";
}
} // namespace

ResearchSession::ResearchSession(IReadingPort& port, const IAttestationVerifier& verifier, NonceLedger& ledger)
    : port_(port), verifier_(verifier), ledger_(ledger), ids_(std::random_device{}()) {}

std::uint64_t ResearchSession::next_id() {
    std::uint64_t v = 0;
    while (v == 0) v = ids_();
    return v;
}

SearchOutcome ResearchSession::search(const std::string& query, unsigned count, const std::atomic<bool>& cancelled) {
    SearchOutcome out;
    if (!provider_) { out.category = "no-provider"; out.detail = "select a provider with /provider"; return out; }
    out.provider = provider_->id();
    std::string why;
    if (!provider_->configured(why)) { out.category = "provider-not-configured"; out.detail = why; return out; }
    if (!port_.online()) { out.category = "offline"; out.detail = "online mode is OFF; use /online on to allow this search"; return out; }
    ProviderRequest req;
    if (!provider_->build_request(query, count, req, why)) { out.category = "query-refused"; out.detail = why; return out; }
    DataPacketManifest m;
    m.id = next_id();
    m.correlation_id = next_id();
    ManifestItem item;
    item.id = 1;
    item.requested_url = req.url;
    item.expected_mime = req.expected_mime;
    item.purpose = "search";
    item.max_bytes = req.max_bytes;
    m.items.push_back(item);
    if (!validate_manifest(m)) { out.category = "request-refused"; out.detail = "provider URL is outside the DataPacket v1 URL policy"; return out; }
    JournalEntry j;
    j.kind = "search"; j.manifest_id = m.id;
    encode_manifest(m, j.dpm1);
    ReadingOutcome r(m);
    {
        HeaderGuard guard{port_};
        if (!req.header_host.empty() && !port_.bind_headers(req.header_host, req.headers)) {
            out.category = "credential-refused"; out.detail = "provider credential could not be bound to its host"; return out;
        }
        for (auto& h : req.headers) for (char& c : h.second) c = '\0';
        ReadingConsignment lane(port_.fetcher(), verifier_, ledger_);
        r = lane.run(m, cancelled);
    }
    r.report.serialize(j.dpr1);
    for (const auto& d : r.delivered) j.packet_sha256.push_back(hex_digest(d.packet.content_sha256));
    journal_.push_back(std::move(j));
    out.tls_lines = port_.hop_lines(1);
    if (r.delivered.empty()) {
        std::string detail;
        const std::string cat = port_.failure(1, detail);
        const ConsignmentEvent* e = last_event(r.report, 1);
        out.category = cat.empty() || cat == "ok" ? (e ? decision_name(e->decision) : "failed") : cat;
        out.detail = detail;
        return out;
    }
    const auto& payload = r.delivered.front().packet.payload;
    const std::string json(payload.begin(), payload.end());
    if (!provider_->parse_results(json, out.results, why)) { out.category = "provider-response-refused"; out.detail = why; return out; }
    results_ = out.results;
    last_query_ = query;
    out.ok = true;
    out.category = out.results.empty() ? "no-results" : "ok";
    return out;
}

ReadOutcome ResearchSession::read(const std::vector<std::string>& urls, const std::vector<std::string>& titles,
                                  const std::atomic<bool>& cancelled) {
    ReadOutcome out;
    if (urls.empty()) { out.failures.push_back("no URL selected"); return out; }
    if (urls.size() > 3) { out.failures.push_back("at most 3 pages per request"); return out; }
    if (!port_.online()) { out.failures.push_back("online mode is OFF; use /online on"); return out; }
    DataPacketManifest m;
    m.id = next_id();
    m.correlation_id = next_id();
    std::vector<std::string> labels;
    for (std::size_t i = 0; i < urls.size(); ++i) {
        std::string canonical, host;
        if (!canonicalise_https_url(urls[i], canonical) || !parse_https_url(canonical, host)) {
            out.failures.push_back(urls[i] + ": url-refused (not a DataPacket v1 https URL: https, DNS name, no port/credentials/IP literal)");
            continue;
        }
        bool dup = false;
        for (const auto& it : m.items) if (it.requested_url == canonical) dup = true;
        if (dup) continue;
        ManifestItem item;
        item.id = m.items.size() + 1;
        item.requested_url = canonical;
        item.expected_mime = "text/html";
        item.purpose = "read";
        item.max_bytes = MaxItemBytes;
        m.items.push_back(item);
        labels.push_back(i < titles.size() ? titles[i] : std::string());
    }
    if (m.items.empty()) return out;
    if (!validate_manifest(m)) { out.failures.push_back("request refused by DataPacket manifest policy"); return out; }
    JournalEntry j;
    j.kind = "read"; j.manifest_id = m.id;
    encode_manifest(m, j.dpm1);
    port_.clear_headers();                                   // pages never receive provider credentials
    ReadingConsignment lane(port_.fetcher(), verifier_, ledger_);
    ReadingOutcome r = lane.run(m, cancelled);
    r.report.serialize(j.dpr1);
    for (std::size_t k = 0; k < m.items.size(); ++k) {
        const ManifestItem& item = m.items[k];
        const ReadItem* got = nullptr;
        for (const auto& d : r.delivered) if (d.item_id == item.id) got = &d;
        if (!got) {
            std::string detail;
            std::string cat = port_.failure(item.id, detail);
            const ConsignmentEvent* e = last_event(r.report, item.id);
            if (cat.empty() || cat == "ok") cat = e ? decision_name(e->decision) : "failed";
            if (e && e->decision == Decision::MimeMismatch)
                detail = "response type '" + e->evidence.detected_mime + "' or encoding is not readable UTF-8 text";
            out.failures.push_back(item.requested_url + ": " + cat + (detail.empty() ? "" : " (" + detail + ")"));
            continue;
        }
        j.packet_sha256.push_back(hex_digest(got->packet.content_sha256));
        // Independent consumer step: decode the exact delivered SDP1 bytes again.
        Packet packet;
        const std::size_t idx = static_cast<std::size_t>(got - r.delivered.data());
        if (idx >= r.encoded_packets.size() || !decode_packet(r.encoded_packets[idx], packet) ||
            packet.kind != PacketKind::PassiveText) {
            out.failures.push_back(item.requested_url + ": packet-decode-refused");
            continue;
        }
        const std::string body(packet.payload.begin(), packet.payload.end());
        ExtractedText ex = (packet.mime == "text/html" || packet.mime == "application/xhtml+xml") ? html_to_text(body, 32768) : plain_to_text(body, 32768);
        Source s;
        s.number = next_number_++;
        s.title = !ex.title.empty() ? ex.title : labels[k];
        s.requested_url = item.requested_url;
        s.final_url = got->provenance.final_url;
        s.host = got->provenance.final_domain;
        s.mime = packet.mime;
        s.digest_hex = hex_digest(packet.content_sha256);
        s.bytes = static_cast<std::uint32_t>(packet.payload.size());
        s.redirect_chain = got->provenance.redirect_chain;
        s.connected_ips = got->provenance.connected_ips;
        s.tls_lines = port_.hop_lines(item.id);
        const ConsignmentEvent* e = last_event(r.report, item.id);
        s.fetched_utc = e ? utc_iso8601(e->timestamp_ms) : std::string();
        s.text = std::move(ex.text);
        s.truncated = ex.truncated;
        s.injection_warning = looks_like_injection(s.text);
        s.provider_query = last_query_;
        if (s.text.empty()) { out.failures.push_back(item.requested_url + ": no-readable-text"); --next_number_; continue; }
        out.added.push_back(s.number);
        sources_.push_back(std::move(s));
        if (sources_.size() > 12) sources_.erase(sources_.begin());
    }
    journal_.push_back(std::move(j));
    return out;
}
} // namespace nanshe::research
